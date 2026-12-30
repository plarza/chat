//! Cross-signing, key backup and recovery (secret storage): `CryptoState` in protocol.ts.
//!
//! - A new account's identity is made at its first start (servers take the first upload of
//!   signing keys without a password, MSC3967), with a key backup.
//! - Recovery puts the identity's keys and the backup key in secret storage, under a recovery
//!   key (or passphrase) only the user has; `recover` takes them back out on another device.
//! - Keys for messages this device can't read are fetched from the backup when it has the key.


use matrix_sdk_crypto::backups::MegolmV1BackupKey;
use matrix_sdk_crypto::olm::ExportedRoomKey;
use matrix_sdk_crypto::secret_storage::SecretStorageKey;
use matrix_sdk_crypto::store::types::BackupDecryptionKey;
use ruma::events::secret::request::SecretName;
use ruma::events::secret_storage::key::SecretStorageKeyEventContent;
use ruma::serde::Raw;
use serde_json::{Value, json};

use crate::client::Client;
use crate::error::{Error, Result};
use crate::{api, crypto};
use matrix_sdk_crypto::types::requests::AnyOutgoingRequest;

#[derive(Default, Clone)]
pub struct State {
    /// First sync and own keys done: whether this device is verified is known.
    pub settled: bool,
    pub enabling: Option<Value>,
    /// An identity reset waiting for the user's approval.
    pub reset: Option<Reset>,
}

#[derive(Clone)]
pub struct Reset {
    pub keys: Value,
    pub signatures: ruma::api::client::keys::upload_signatures::v3::Request,
    pub device_keys: Option<matrix_sdk_crypto::types::requests::OutgoingRequest>,
    pub session: Option<String>,
    pub oauth: bool,
}

const SECRETS: [&str; 4] = ["m.cross_signing.master", "m.cross_signing.self_signing", "m.cross_signing.user_signing", "m.megolm_backup.v1"];

fn me(c: &Client) -> Result<ruma::OwnedUserId> {
    ruma::UserId::parse(c.me.as_str()).map_err(|_| Error::invalid("Bad user id"))
}

/// The crypto state, shown again if it changed.
pub async fn show(c: &Client) {
    let st = c.recovery.borrow().clone();
    let me = match me(c) {
        Ok(m) => m,
        Err(_) => return,
    };
    let verification = if !st.settled {
        "unknown"
    } else {
        match c.olm.get_device(&me, c.olm.device_id(), None).await {
            Ok(Some(d)) if d.is_cross_signed_by_owner() => "verified",
            Ok(_) => "unverified",
            Err(_) => "unknown",
        }
    };
    let status = c.olm.cross_signing_status().await;
    let have_all = status.has_master && status.has_self_signing && status.has_user_signing;
    let backup_key = c.olm.backup_machine().get_backup_keys().await.ok().and_then(|k| k.decryption_key);
    let default_key = c.account_data("m.secret_storage.default_key").and_then(|v| v["key"].as_str().map(str::to_owned));
    let recovery = match &default_key {
        None if st.settled => "disabled",
        None => "unknown",
        Some(_) if have_all && backup_key.is_some() => "enabled",
        Some(_) => "incomplete",
    };
    let backup = if c.olm.backup_machine().enabled().await { "enabled" } else { "unknown" };
    let others = match c.olm.get_user_devices(&me, None).await {
        Ok(devs) => devs.devices().any(|d| d.device_id() != c.olm.device_id() && d.is_cross_signed_by_owner() && !d.is_dehydrated()),
        Err(_) => false,
    };
    // The room keys this device holds, and how many of them are in the backup.
    let keys = c.olm.backup_machine().room_key_counts().await.map(|k| json!({ "total": k.total, "backedUp": k.backed_up })).unwrap_or(serde_json::Value::Null);
    let mut v = json!({ "verification": verification, "recovery": recovery, "backup": backup, "hasOtherDevices": others, "keys": keys });
    if let Some(e) = &st.enabling {
        v["enabling"] = e.clone();
    }
    c.feeds.set("crypto", v.to_string());
}

/// Starts the account's crypto housekeeping: settle (first sync, own keys), make an identity
/// for a new account, keep backing up, and keep the UI's crypto state current.
pub fn watch(c: &Client) {
    let c = c.clone();
    c.runtime.clone().spawn(async move {
        // What's known already (recovery, backup), at once.
        show(&c).await;
        // Wait for the first sync and the machine's own keys query.
        c.runtime.until("crypto-ready",60_000,||c.sync.borrow().pos.is_some() && !c.crypto_busy.get()).await;
        if c.stopped.get() {return}
        if let Ok(me) = me(&c) {
            let _ = c.olm.update_tracked_users([me.as_ref()]).await;
            let _ = crypto::send_outgoing(&c).await;
            if let Err(e) = ensure_identity(&c).await {
                aza_rt::warn!("couldn't set up this account's identity", why = aza_rt::kind(&e), status = e.status());
            }
        }
        // Signed, but never read back (the app before this one didn't): it would ask to be verified.
        if let Ok(me) = me(&c)
            && c.olm.cross_signing_status().await.has_self_signing
            && matches!(c.olm.get_device(&me, c.olm.device_id(), None).await, Ok(Some(d)) if !d.is_cross_signed_by_owner())
        {
            let (id, query) = c.olm.query_keys_for_users([me.as_ref()]);
            let _ = crypto::query_keys(&c, &id, &query).await;
        }
        c.recovery.borrow_mut().settled = true;
        show(&c).await;
        // From here on: back up new keys, and follow changes.
        loop {
            if c.stopped.get() {
                break;
            }
            let generation=c.runtime.keys.get();
            let mut retry=false;
            if let Err(e) = take_backup_key(&c).await {
                retry=true;
                aza_rt::warn!("the backup's key from another device didn't take", why = aza_rt::kind(&e), status = e.status());
            }
            if let Err(e) = backup_round(&c, None).await
                && !matches!(e, Error::SignedOut { .. })
            {
                retry=true;
                aza_rt::warn!("backing up keys failed", why = aza_rt::kind(&e), status = e.status());
            }
            show(&c).await;
            c.runtime.until("keys",if retry {10_000} else {300_000},||generation!=c.runtime.keys.get()).await;
        }
    });
}

/// A new account (no identity on the server): make one, and a backup.
async fn ensure_identity(c: &Client) -> Result<()> {
    let me = me(c)?;
    let has_identity = c.olm.get_identity(&me, None).await?.is_some();
    if has_identity {
        // An existing backup we hold the key for: use it.
        resume_backup(c).await.ok();
        return Ok(());
    }
    let req = c.olm.bootstrap_cross_signing(false).await.map_err(|e| Error::Crypto(e.to_string()))?;
    upload_signing_keys(c, &serde_json::to_value(signing_body(&req.upload_signing_keys_req))?, None).await?;
    if let Some(r) = req.upload_keys_req {
        crypto::send_request(c, &r).await?;
    }
    crypto::send_request(c, &req.upload_signatures_req.into()).await?;
    if server_backup(c).await?.is_none() {
        create_backup(c).await?;
    }
    Ok(())
}

fn signing_body(r: &matrix_sdk_crypto::types::requests::UploadSigningKeysRequest) -> Value {
    json!({ "master_key": r.master_key, "self_signing_key": r.self_signing_key, "user_signing_key": r.user_signing_key })
}

/// Uploads cross-signing keys, with `auth` when the server wants it. A 401 that asks for
/// interactive auth comes back as the error, its body holding the flows and session.
async fn upload_signing_keys(c: &Client, body: &Value, auth: Option<Value>) -> Result<()> {
    let mut body = body.clone();
    if let Some(a) = auth {
        body["auth"] = a;
    }
    c.api.post("/_matrix/client/v3/keys/device_signing/upload", &body).await?;
    Ok(())
}

async fn server_backup(c: &Client) -> Result<Option<Value>> {
    match c.api.get("/_matrix/client/v3/room_keys/version").await {
        Ok(v) => Ok(Some(v)),
        Err(e) if e.status() == Some(404) => Ok(None),
        Err(e) => Err(e),
    }
}

/// Makes a new backup on the server, signed by this identity, and starts backing up to it.
async fn create_backup(c: &Client) -> Result<BackupDecryptionKey> {
    let key = BackupDecryptionKey::new();
    let mut info = key.to_backup_info();
    c.olm.backup_machine().sign_backup(&mut info).await.map_err(|e| Error::Crypto(e.to_string()))?;
    let info: Value = serde_json::to_value(&info)?;
    let v = c.api.post("/_matrix/client/v3/room_keys/version", &info).await?;
    let version = v["version"].as_str().ok_or_else(|| Error::invalid("No backup version came back"))?.to_owned();
    // It's empty: what was in the one before has to go into it too, and counts as backed up until that one is given up.
    c.olm.backup_machine().disable_backup().await?;
    enable_backup(c, &key, &version).await?;
    Ok(key)
}

async fn enable_backup(c: &Client, key: &BackupDecryptionKey, version: &str) -> Result<()> {
    let public: MegolmV1BackupKey = key.megolm_v1_public_key();
    public.set_version(version.to_owned());
    c.olm.backup_machine().save_decryption_key(Some(key.clone()), Some(version.to_owned())).await?;
    c.olm.backup_machine().enable_backup_v1(public).await?;
    Ok(())
}

/// The server's backup, when this device holds its key: back up to it.
async fn resume_backup(c: &Client) -> Result<()> {
    if c.olm.backup_machine().enabled().await {
        return Ok(());
    }
    let keys = c.olm.backup_machine().get_backup_keys().await?;
    let (Some(key), Some(info)) = (keys.decryption_key, server_backup(c).await?) else { return Ok(()) };
    let parsed: matrix_sdk_crypto::types::RoomKeyBackupInfo = serde_json::from_value(info.clone())?;
    if key.backup_key_matches(&parsed)
        && let Some(version) = info["version"].as_str()
    {
        enable_backup(c, &key, version).await?;
    }
    Ok(())
}

/// The backup's key, as another device of yours tells it to one it has just verified: with it,
/// messages from before this device can be read.
async fn take_backup_key(c: &Client) -> Result<()> {
    if c.olm.backup_machine().get_backup_keys().await?.decryption_key.is_some() {
        return Ok(());
    }
    let told = c.olm.store().get_secrets_from_inbox(&SecretName::RecoveryKey).await?;
    if told.is_empty() {
        return Ok(());
    }
    if let Some(info) = server_backup(c).await? {
        let parsed: matrix_sdk_crypto::types::RoomKeyBackupInfo = serde_json::from_value(info.clone())?;
        let key = told.iter().filter_map(|k| BackupDecryptionKey::from_base64(k).ok()).find(|k| k.backup_key_matches(&parsed));
        if let (Some(key), Some(version)) = (key, info["version"].as_str()) {
            enable_backup(c, &key, version).await?;
            let c = c.clone();
            c.runtime.clone().spawn(async move {
                if let Err(e) = download_all(&c).await {
                    aza_rt::warn!("reading the backup failed", why = aza_rt::kind(&e), status = e.status());
                }
            });
        }
    }
    c.olm.store().delete_secrets_from_inbox(&SecretName::RecoveryKey).await?;
    Ok(())
}

/// Uploads room keys not yet backed up. `progress(done, total)` as it goes.
async fn backup_round(c: &Client, progress: Option<&dyn Fn(u64, u64)>) -> Result<()> {
    if !c.olm.backup_machine().enabled().await {
        return Ok(());
    }
    loop {
        let Some((id, req)) = c.olm.backup_machine().backup().await? else { break };
        let path = format!("/_matrix/client/v3/room_keys/keys?version={}", api::encode(&req.version));
        let res = c.api.put(&path, &json!({ "rooms": req.rooms })).await;
        match res {
            Ok(v) => {
                let etag = v["etag"].as_str().unwrap_or_default().to_owned();
                let count = ruma::UInt::new_saturating(v["count"].as_u64().unwrap_or(0));
                let response = ruma::api::client::backup::add_backup_keys::v3::Response::new(etag, count);
                c.olm.mark_request_as_sent(&id, &response).await?;
            }
            Err(e) if matches!(e.errcode(), Some("M_WRONG_ROOM_KEYS_VERSION")) || e.status() == Some(404) => {
                // The backup was replaced or deleted elsewhere.
                c.olm.backup_machine().disable_backup().await?;
                break;
            }
            Err(e) => return Err(e),
        }
        if let Some(p) = progress {
            let counts = c.olm.backup_machine().room_key_counts().await?;
            p(counts.backed_up as u64, counts.total as u64);
        }
    }
    Ok(())
}

fn secret_storage_key(c: &Client, input: Option<&str>) -> Result<(String, Option<SecretStorageKey>)> {
    let id = c.account_data("m.secret_storage.default_key").and_then(|v| v["key"].as_str().map(str::to_owned)).ok_or_else(|| Error::invalid("Recovery isn't set up"))?;
    let Some(input) = input else { return Ok((id, None)) };
    let content = c.account_data(&format!("m.secret_storage.key.{id}")).ok_or_else(|| Error::invalid("The recovery key's description is missing"))?;
    let content: SecretStorageKeyEventContent = {
        let mut v = content;
        v["key_id"] = Value::String(id.clone());
        let raw: Raw<SecretStorageKeyEventContent> = Raw::from_json(serde_json::value::to_raw_value(&v)?);
        ruma::events::RawExt::deserialize_with_type(&raw, &format!("m.secret_storage.key.{id}"))
            .map_err(|e| Error::invalid(format!("The recovery key's description doesn't read: {e}")))?
    };
    let key = SecretStorageKey::from_account_data(input, content).map_err(|_| Error::invalid("That recovery key isn't right"))?;
    Ok((id, Some(key)))
}

fn read_secret(c: &Client, key: &SecretStorageKey, name: &str) -> Option<String> {
    let data = c.account_data(name)?;
    let enc = data["encrypted"].get(key.key_id())?;
    let parsed: matrix_sdk_crypto::secret_storage::AesHmacSha2EncryptedData = serde_json::from_value(enc.clone()).ok()?;
    let plain = key.decrypt(&parsed, &SecretName::from(name)).ok()?;
    String::from_utf8(plain).ok()
}

/// Unlocks this device's crypto with the recovery key (or passphrase).
pub async fn recover(c: &Client, input: &str) -> Result<()> {
    let (_, key) = secret_storage_key(c, Some(input.trim()))?;
    let key = key.expect("asked with input");
    let master = read_secret(c, &key, SECRETS[0]);
    let self_signing = read_secret(c, &key, SECRETS[1]);
    let user_signing = read_secret(c, &key, SECRETS[2]);
    if master.is_none() && self_signing.is_none() && user_signing.is_none() {
        return Err(Error::invalid("That recovery key isn't right"));
    }
    // The private keys only take against the identity the server has for us: on a device just
    // signed in, sync may not have fetched it yet.
    let me = me(c)?;
    c.olm.update_tracked_users([me.as_ref()]).await?;
    crypto::send_outgoing_of(c, |r| matches!(r, AnyOutgoingRequest::KeysQuery(_))).await?;
    let export = matrix_sdk_crypto::store::types::CrossSigningKeyExport { master_key: master, self_signing_key: self_signing, user_signing_key: user_signing };
    c.olm.import_cross_signing_keys(export).await.map_err(|e| Error::Crypto(e.to_string()))?;
    if !c.olm.cross_signing_status().await.has_self_signing {
        return Err(Error::invalid("That recovery key doesn't hold this account's keys"));
    }
    // This device, signed by the identity it now holds.
    if let Some(device) = c.olm.get_device(&me, c.olm.device_id(), None).await? {
        let req = device.verify().await.map_err(|e| Error::Crypto(e.to_string()))?;
        crypto::send_request(c, &req.into()).await?;
    }
    if let Some(b) = read_secret(c, &key, SECRETS[3])
        && let Ok(k) = BackupDecryptionKey::from_base64(&b)
        && let Some(info) = server_backup(c).await?
        && let Some(version) = info["version"].as_str()
    {
        enable_backup(c, &k, version).await?;
        let c2 = c.clone();
        c.runtime.clone().spawn(async move {
            let _ = download_all(&c2).await;
        });
    }
    show(c).await;
    Ok(())
}

/// Sets up recovery: identity and backup made if missing, their keys put in secret storage
/// under a new recovery key. Answers the key to write down.
pub async fn enable(c: &Client, passphrase: Option<&str>) -> Result<String> {
    let me = me(c)?;
    set_enabling(c, Some(json!({ "step": "Setting up" }))).await;
    let out = async {
        if c.olm.get_identity(&me, None).await?.is_none() {
            ensure_identity(c).await?;
        }
        let status = c.olm.cross_signing_status().await;
        if !(status.has_master && status.has_self_signing && status.has_user_signing) {
            return Err(Error::invalid("Verify this device or enter your recovery key first"));
        }
        let mut key = c.olm.backup_machine().get_backup_keys().await?.decryption_key;
        if key.is_none() || !c.olm.backup_machine().enabled().await {
            key = Some(create_backup(c).await?);
        }
        let backup_key = key.expect("made above");
        let ssss = match passphrase {
            Some(p) if !p.is_empty() => SecretStorageKey::new_from_passphrase(p),
            _ => SecretStorageKey::new(),
        };
        store_secrets(c, &ssss, Some(&backup_key)).await?;
        let cc = c.clone();
        let report = move |done: u64, total: u64| {
            cc.recovery.borrow_mut().enabling = Some(json!({ "step": "Backing up keys", "done": done, "total": total }));
            let c3 = cc.clone();
            cc.runtime.clone().spawn(async move { show(&c3).await });
        };
        backup_round(c, Some(&report)).await?;
        Ok(ssss.to_base58())
    }
    .await;
    set_enabling(c, None).await;
    out
}

async fn set_enabling(c: &Client, v: Option<Value>) {
    c.recovery.borrow_mut().enabling = v;
    show(c).await;
}

/// Puts the identity's keys (and the backup key) in secret storage under `ssss`, its default.
async fn store_secrets(c: &Client, ssss: &SecretStorageKey, backup: Option<&BackupDecryptionKey>) -> Result<()> {
    let export = c.olm.export_cross_signing_keys().await?.ok_or_else(|| Error::invalid("This device doesn't hold the identity's keys"))?;
    let content = serde_json::to_value(ssss.event_content())?;
    c.put_account_data(&format!("m.secret_storage.key.{}", ssss.key_id()), content).await?;
    let mut secrets: Vec<(&str, String)> = Vec::new();
    if let Some(k) = &export.master_key {
        secrets.push((SECRETS[0], k.clone()));
    }
    if let Some(k) = &export.self_signing_key {
        secrets.push((SECRETS[1], k.clone()));
    }
    if let Some(k) = &export.user_signing_key {
        secrets.push((SECRETS[2], k.clone()));
    }
    if let Some(b) = backup {
        secrets.push((SECRETS[3], b.to_base64()));
    }
    for (name, secret) in secrets {
        let enc = ssss.encrypt(secret.into_bytes(), &SecretName::from(name));
        c.put_account_data(name, json!({ "encrypted": { ssss.key_id(): enc } })).await?;
    }
    c.put_account_data("m.secret_storage.default_key", json!({ "key": ssss.key_id() })).await?;
    Ok(())
}

/// A new recovery key for the same secrets.
pub async fn reset_key(c: &Client) -> Result<String> {
    let backup = c.olm.backup_machine().get_backup_keys().await?.decryption_key;
    let ssss = SecretStorageKey::new();
    store_secrets(c, &ssss, backup.as_ref()).await?;
    show(c).await;
    Ok(ssss.to_base58())
}

/// Starts replacing the account's identity. Answers what the server needs to allow it, or
/// nothing when it went through without.
pub async fn reset_identity(c: &Client) -> Result<Value> {
    let req = c.olm.bootstrap_cross_signing(true).await.map_err(|e| Error::Crypto(e.to_string()))?;
    let body = serde_json::to_value(signing_body(&req.upload_signing_keys_req))?;
    let signatures = req.upload_signatures_req.clone();
    match upload_signing_keys(c, &body, None).await {
        Ok(()) => {
            finish_reset(c, req.upload_keys_req, signatures).await?;
            Ok(Value::Null)
        }
        Err(Error::Server { status: 401, body: err, .. }) => {
            let session = err["session"].as_str().map(str::to_owned);
            let flows = err["flows"].as_array().cloned().unwrap_or_default();
            let oauth = flows.iter().any(|f| f["stages"].as_array().is_some_and(|s| s.iter().any(|x| x == "m.oauth" || x == "org.matrix.cross_signing_reset")));
            let password = flows.iter().any(|f| f["stages"] == json!(["m.login.password"]));
            c.recovery.borrow_mut().reset = Some(Reset { keys: body, signatures, device_keys: req.upload_keys_req, session: session.clone(), oauth });
            if oauth {
                let url = err["params"]["m.oauth"]["url"]
                    .as_str()
                    .or(err["params"]["org.matrix.cross_signing_reset"]["url"].as_str())
                    .map(str::to_owned)
                    .or_else(|| c.api.session().oauth.and_then(|o| o.account_management_uri).map(|u| format!("{u}?action=org.matrix.cross_signing_reset")));
                Ok(json!({ "kind": "oauth", "approvalUrl": url }))
            } else if password {
                Ok(json!({ "kind": "password" }))
            } else {
                Err(Error::invalid("This server can't reset your identity from here"))
            }
        }
        Err(e) => Err(e),
    }
}

pub async fn confirm_reset(c: &Client, password: Option<&str>) -> Result<()> {
    let pending = c.recovery.borrow().reset.clone().ok_or_else(|| Error::invalid("No reset in progress"))?;
    let auth = if pending.oauth {
        json!({ "type": "m.oauth", "session": pending.session })
    } else {
        json!({ "type": "m.login.password", "session": pending.session, "identifier": { "type": "m.id.user", "user": c.me }, "password": password.unwrap_or_default() })
    };
    upload_signing_keys(c, &pending.keys, Some(auth)).await?;
    c.recovery.borrow_mut().reset = None;
    finish_reset(c, pending.device_keys, pending.signatures).await
}

async fn finish_reset(c: &Client, keys: Option<matrix_sdk_crypto::types::requests::OutgoingRequest>, signatures: ruma::api::client::keys::upload_signatures::v3::Request) -> Result<()> {
    if let Some(r) = keys {
        crypto::send_request(c, &r).await?;
    }
    let _: ruma::api::client::keys::upload_signatures::v3::Response = c.api.ruma(signatures).await?;
    // The recovery key holds the old identity's keys: it's none any more, and settings offer to make one.
    c.put_account_data("m.secret_storage.default_key", json!({})).await?;
    // The old backup's key went with the old identity: a new one, with all this device can read in it.
    if create_backup(c).await.is_ok() {
        backup_round(c, None).await.ok();
    }
    show(c).await;
    Ok(())
}

pub fn cancel_reset(c: &Client) {
    c.recovery.borrow_mut().reset = None;
}

/// Fetches keys from the backup for sessions this device lacks; decrypts what waited for them.
pub async fn download_sessions(c: &Client, wanted: &[(String, String)]) -> Result<()> {
    let keys = c.olm.backup_machine().get_backup_keys().await?;
    let (Some(key), Some(version)) = (keys.decryption_key, keys.backup_version) else { return Ok(()) };
    let mut exported = Vec::new();
    for (room, session) in wanted {
        let path = format!("/_matrix/client/v3/room_keys/keys/{}/{}?version={}", api::encode(room), api::encode(session), api::encode(&version));
        let Ok(v) = c.api.get(&path).await else { continue };
        if let Some(k) = decrypt_backed_up(&key, room, session, &v) {
            exported.push(k);
        }
    }
    import(c, exported, &version).await
}

fn decrypt_backed_up(key: &BackupDecryptionKey, room: &str, session: &str, data: &Value) -> Option<ExportedRoomKey> {
    let sd: ruma::api::client::backup::EncryptedSessionData = serde_json::from_value(data["session_data"].clone()).ok()?;
    let backed = key.decrypt_session_data(sd).ok()?;
    let room_id = ruma::RoomId::parse(room).ok()?;
    Some(ExportedRoomKey::from_backed_up_room_key(room_id, session.to_owned(), backed))
}

async fn import(c: &Client, keys: Vec<ExportedRoomKey>, version: &str) -> Result<()> {
    if keys.is_empty() {
        return Ok(());
    }
    let pairs: Vec<(String, String)> = keys.iter().map(|k| (k.room_id.to_string(), k.session_id.clone())).collect();
    c.olm.store().import_room_keys(keys, Some(version), |_, _| {}).await?;
    crypto::keys_arrived(c, &pairs).await;
    Ok(())
}

/// Every key in the backup (after recovering): old messages become readable.
pub async fn download_all(c: &Client) -> Result<()> {
    let keys = c.olm.backup_machine().get_backup_keys().await?;
    let (Some(key), Some(version)) = (keys.decryption_key, keys.backup_version) else { return Ok(()) };
    let v = c.api.get(&format!("/_matrix/client/v3/room_keys/keys?version={}", api::encode(&version))).await?;
    let mut exported = Vec::new();
    for (room, r) in v["rooms"].as_object().into_iter().flatten() {
        for (session, data) in r["sessions"].as_object().into_iter().flatten() {
            if let Some(k) = decrypt_backed_up(&key, room, session, data) {
                exported.push(k);
            }
        }
    }
    import(c, exported, &version).await
}
