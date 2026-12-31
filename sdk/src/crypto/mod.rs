//! End-to-end encryption: the OlmMachine, fed by sync and sent out by a pump.
//!
//! - Every request the machine wants (key uploads, queries, claims, to-device messages,
//!   signatures, in-room verification) goes out from one pump, one at a time, and is marked sent
//!   when it's answered. A failure leaves it queued in the machine for the next round.
//! - Timeline events are decrypted as they arrive; one that can't be yet is stored encrypted,
//!   with the session it waits for (indexed in the store). When that session's key arrives
//!   (to-device, a backup, a forward), exactly those events are decrypted again, wherever they
//!   are stored: nothing else is scanned. A decrypted event keeps its envelope, not its
//!   ciphertext.

pub mod recovery;
pub mod verify;

use std::collections::{BTreeMap, BTreeSet};
use std::time::Duration;

use matrix_sdk_crypto::types::requests::{AnyOutgoingRequest, KeysQueryRequest, OutgoingRequest, ToDeviceRequest};
use matrix_sdk_crypto::{
    CollectStrategy, DecryptionSettings, EncryptionSettings, EncryptionSyncChanges, RoomEventDecryptionResult, TrustRequirement,
};
use matrix_sdk_crypto::store::types::RoomKeyInfo;
use matrix_sdk_common::deserialized_responses::{ProcessedToDeviceEvent, UnableToDecryptReason, VerificationLevel, VerificationState, DeviceLinkProblem};
use ruma::api::client::keys::{claim_keys, get_keys, upload_keys, upload_signatures};
use ruma::api::client::{message::send_message_event, to_device::send_event_to_device};
use ruma::api::IncomingResponseExt;
use ruma::events::room::history_visibility::HistoryVisibility;
use ruma::serde::Raw;
use ruma::{OwnedUserId, RoomId, UserId};
use serde_json::{Value, json};

use crate::client::Client;
use crate::error::{Error, Result};
use crate::model::{EvRecord, Utd};
use crate::{api, rt};

pub fn settings() -> DecryptionSettings {
    DecryptionSettings { sender_device_trust_requirement: TrustRequirement::Untrusted }
}

pub async fn receive_sync(
    c: &Client,
    to_device: &[&serde_json::value::RawValue],
    lists: Option<(&Vec<String>, &Vec<String>)>,
    counts: Option<&BTreeMap<String, u64>>,
    fallback: Option<&Vec<String>>,
    next_batch: Option<String>,
) -> Result<(Vec<ProcessedToDeviceEvent>, Vec<RoomKeyInfo>)> {
    let events: Vec<Raw<ruma::events::AnyToDeviceEvent>> =
        to_device.iter().filter_map(|r| serde_json::from_str(r.get()).ok()).collect();
    let mut changed_devices = ruma::api::client::sync::sync_events::DeviceLists::new();
    if let Some((changed, left)) = lists {
        changed_devices.changed = changed.iter().filter_map(|u| UserId::parse(u).ok()).collect();
        changed_devices.left = left.iter().filter_map(|u| UserId::parse(u).ok()).collect();
    }
    let counts: BTreeMap<ruma::OneTimeKeyAlgorithm, ruma::UInt> = counts
        .map(|m| m.iter().map(|(k, v)| (ruma::OneTimeKeyAlgorithm::from(k.as_str()), ruma::UInt::new_saturating(*v))).collect())
        .unwrap_or_default();
    let fallback: Option<Vec<ruma::OneTimeKeyAlgorithm>> = fallback.map(|f| f.iter().map(|k| ruma::OneTimeKeyAlgorithm::from(k.as_str())).collect());
    let changes = EncryptionSyncChanges {
        to_device_events: events,
        changed_devices: &changed_devices,
        one_time_keys_counts: &counts,
        unused_fallback_keys: fallback.as_deref(),
        next_batch_token: next_batch,
    };
    let out = c.olm.receive_sync_changes_msc4186(changes, &settings()).await?;
    // Mostly one that came twice, whose key is here. One that isn't is gone for good.
    let unread = out.0.iter().filter(|e| matches!(e, ProcessedToDeviceEvent::UnableToDecrypt { .. } | ProcessedToDeviceEvent::Invalid(_))).count();
    if unread > 0 {
        aza_rt::warn!("messages to this device couldn't be read", count = unread, of = out.0.len());
    }
    Ok(out)
}

/// Why an event can't be read, in a word or two for the UI.
pub(crate) fn utd_cause(reason: &UnableToDecryptReason) -> String {
    use UnableToDecryptReason::*;
    match reason {
        MissingMegolmSession { withheld_code: Some(code) } => match code.as_str() {
            "m.unverified" => "Withheld from unverified devices".into(),
            "m.blacklisted" | "m.unauthorised" => "Withheld by sender".into(),
            _ => "Withheld by sender".into(),
        },
        SenderIdentityNotTrusted(VerificationLevel::VerificationViolation) => "Sender identity changed".into(),
        SenderIdentityNotTrusted(VerificationLevel::UnsignedDevice) => "Unverified sender device".into(),
        SenderIdentityNotTrusted(_) => "Unknown sender device".into(),
        MalformedEncryptedEvent | PayloadDeserializationFailure | MismatchedIdentityKeys => "Damaged in sending".into(),
        _ => "Unable to decrypt".into(),
    }
}

pub fn shield(state: &VerificationState) -> Option<(bool, String)> {
    match state {
        VerificationState::Verified => None,
        VerificationState::Unverified(level) => match level {
            VerificationLevel::UnverifiedIdentity => None,
            VerificationLevel::VerificationViolation => Some((true, "Identity changed".into())),
            VerificationLevel::UnsignedDevice => Some((true, "Unverified device".into())),
            VerificationLevel::None(DeviceLinkProblem::MissingDevice) => Some((true, "Unknown device".into())),
            VerificationLevel::None(DeviceLinkProblem::InsecureSource) => Some((false, "Authenticity unknown".into())),
            VerificationLevel::MismatchedSender => Some((true, "Sender mismatch".into())),
        },
    }
}

/// Decrypts an event record in place, if it's encrypted.
pub async fn decrypt_record(c: &Client, room: &str, rec: &mut EvRecord) {
    if !rec.raw.contains("\"m.room.encrypted\"") {
        return;
    }
    let Ok(v) = serde_json::from_str::<Value>(&rec.raw) else { return };
    if v.get("type").and_then(Value::as_str) != Some("m.room.encrypted") || v["unsigned"].get("redacted_because").is_some() {
        return;
    }
    let Ok(room_id) = RoomId::parse(room) else { return };
    let raw: Raw<matrix_sdk_crypto::types::events::room::encrypted::EncryptedEvent> = Raw::from_json(serde_json::value::to_raw_value(&v).expect("valid json"));
    match c.olm.try_decrypt_room_event(&raw, &room_id, &settings()).await {
        Ok(RoomEventDecryptionResult::Decrypted(d)) => {
            rec.clear = Some(d.event.json().get().to_owned());
            rec.shield = shield(&d.encryption_info.verification_state);
            rec.utd = None;
            // Read once, the ciphertext is only weight: the envelope (sender, session, relation) stays.
            let mut envelope = v;
            if let Some(c) = envelope.get_mut("content").and_then(Value::as_object_mut) {
                c.remove("ciphertext");
            }
            rec.raw = envelope.to_string();
        }
        Ok(RoomEventDecryptionResult::UnableToDecrypt(info)) => {
            let session_id = info.session_id.or_else(|| v["content"]["session_id"].as_str().map(str::to_owned));
            rec.utd = Some(Utd { session_id, cause: utd_cause(&info.reason) });
        }
        Err(e) => {
            aza_rt::warn!("decrypting failed", why = aza_rt::kind(&e));
            rec.utd = Some(Utd { session_id: v["content"]["session_id"].as_str().map(str::to_owned), cause: "Unable to decrypt".into() });
        }
    }
}

/// Tries again the loaded events of a room with these seqs (after loading them from the store).
pub async fn retry_seqs(c: &Client, room: &str, seqs: &[i64]) {
    let recs: Vec<EvRecord> = c
        .with_room(room, |r| r.events().iter().filter(|e| seqs.contains(&e.rec.seq)).map(|e| e.rec.clone()).collect())
        .unwrap_or_default();
    redecrypt(c, room, recs).await;
}

async fn redecrypt(c: &Client, room: &str, recs: Vec<EvRecord>) -> bool {
    let mut any = false;
    for mut rec in recs {
        let before = rec.utd.clone();
        decrypt_record(c, room, &mut rec).await;
        if rec.utd != before || rec.clear.is_some() {
            any = true;
            c.with_room_mut(room, |r| r.replace(rec));
        }
    }
    any
}

/// Room keys arrived: decrypt the stored events that waited for them, loaded or not.
pub async fn keys_arrived(c: &Client, keys: &[(String, String)]) {
    if keys.is_empty() {
        return;
    }
    let sessions: Vec<String> = keys.iter().map(|(_, s)| s.clone()).collect::<BTreeSet<_>>().into_iter().collect();
    let waiting = match c.store.waiting_for(sessions).await {
        Ok(w) => w,
        Err(e) => return aza_rt::warn!("couldn't look for messages without keys", why = aza_rt::kind(&e)),
    };
    let mut changed = BTreeSet::new();
    for (room, mut rec) in waiting {
        let before = rec.utd.clone();
        decrypt_record(c, &room, &mut rec).await;
        if rec.utd == before && rec.clear.is_none() {
            continue;
        }
        c.with_room_mut(&room, |r| {
            // Loaded: replaced where it's shown. Either way, written back.
            if r.replace(rec.clone()).is_none() {
                if let Some(e) = crate::model::Event::parse(rec) {
                    r.unsaved.push(std::rc::Rc::new(e));
                }
            }
        });
        changed.insert(room);
    }
    if !changed.is_empty() {
        let _ = c.persist(crate::store::Batch::default(), false).await;
        c.refresh(&changed);
    }
}

/// Looks again at every stored message that couldn't be read.
pub async fn retry_all(c: &Client) {
    match c.store.missing_sessions().await {
        Ok(missing) => keys_arrived(c, &missing).await,
        Err(e) => aza_rt::warn!("couldn't look for messages without keys", why = aza_rt::kind(&e)),
    }
}

pub async fn after_sync(c: &Client, to_device: Vec<ProcessedToDeviceEvent>, keys: Vec<RoomKeyInfo>) {
    let keys: Vec<(String, String)> = keys.into_iter().map(|k| (k.room_id.to_string(), k.session_id)).collect();
    if !keys.is_empty() || !to_device.is_empty() { c.runtime.keys_changed(); }
    keys_arrived(c, &keys).await;
    for ev in &to_device {
        if let ProcessedToDeviceEvent::Decrypted { raw, .. } | ProcessedToDeviceEvent::PlainText(raw) = ev
            && let Ok(v) = raw.deserialize_as_unchecked::<Value>()
        {
            crate::crypto::verify::to_device(c, &v);
            let kind = v["type"].as_str().unwrap_or_default();
            let internal = kind.starts_with("m.room_key") || kind.starts_with("m.secret.") || kind.starts_with("m.key.verification.") || kind == "m.dummy" || kind == "m.forwarded_room_key" || kind == "m.room.encrypted";
            if !internal && !c.watched.borrow().is_empty() {
                let mut out = v.clone();
                out["encrypted"] = matches!(ev, ProcessedToDeviceEvent::Decrypted { .. }).into();
                c.feeds.event("toDevice", out.to_string());
            }
        }
    }
    crate::crypto::verify::poll(c);
}

/// Starts tracking the devices of everyone in an encrypted room.
pub async fn track_members(c: &Client, room: &str) {
    let users: Vec<OwnedUserId> = c
        .with_room(room, |r| {
            r.rec.members()
                .filter(|(_, m)| matches!(m["content"]["membership"].as_str(), Some("join") | Some("invite")))
                .filter_map(|(u, _)| UserId::parse(u.as_str()).ok())
                .collect()
        })
        .unwrap_or_default();
    if let Err(e) = c.olm.update_tracked_users(users.iter().map(|u| u.as_ref())).await {
        aza_rt::warn!("tracking members failed", why = aza_rt::kind(&e));
    }
}

/// Sends what the machine wants sent, until it wants nothing. One pump at a time; asked while
/// running, it goes round once more.
pub fn pump(c: &Client) {
    if c.crypto_busy.get() {
        c.crypto_again.set(true);
        return;
    }
    c.crypto_busy.set(true);
    let c = c.clone();
    c.runtime.clone().spawn(async move {
        loop {
            c.crypto_again.set(false);
            if let Err(e) = send_outgoing(&c).await {
                if matches!(e, Error::SignedOut { .. }) {
                    break;
                }
                aza_rt::warn!("an encryption request failed", why = aza_rt::kind(&e), status = e.status());
                rt::sleep(2_000).await;
                c.crypto_again.set(true);
            }
            if !c.crypto_again.get() || c.stopped.get() {
                break;
            }
        }
        c.crypto_busy.set(false);
        c.runtime.signal("crypto-ready");
    });
}

pub async fn send_outgoing(c: &Client) -> Result<()> {
    let requests = c.olm.outgoing_requests().await?;
    for r in requests {
        send_request(c, &r).await?;
    }
    Ok(())
}

pub async fn send_to_device(c: &Client, r: &ToDeviceRequest) -> Result<()> {
    let path = format!("/_matrix/client/v3/sendToDevice/{}/{}", api::encode(&r.event_type.to_string()), api::encode(r.txn_id.as_str()));
    c.api.put(&path, &json!({ "messages": r.messages })).await?;
    Ok(())
}

pub(crate) async fn query_keys(c: &Client, id: &ruma::TransactionId, req: &KeysQueryRequest) -> Result<()> {
    let body = json!({ "device_keys": req.device_keys, "timeout": req.timeout.map(|t| t.as_millis() as u64) });
    let res = c.api.send("POST", "/_matrix/client/v3/keys/query", Some(&serde_json::to_vec(&body)?), Some("application/json"), api::TIMEOUT_MS).await?;
    let res = get_keys::v3::Response::try_from_http_response(http::Response::builder().status(200).body(res.body.as_slice()).expect("valid response"))
        .map_err(|e| Error::invalid(e.to_string()))?;
    c.olm.mark_request_as_sent(id, &res).await?;
    // Whether this device is verified, and what others there are, may have changed.
    if req.device_keys.keys().any(|u| u.as_str() == c.me) {
        c.runtime.keys_changed();
    }
    Ok(())
}

pub async fn send_request(c: &Client, r: &OutgoingRequest) -> Result<()> {
    let id = r.request_id();
    match r.request() {
        AnyOutgoingRequest::KeysUpload(req) => {
            let res: upload_keys::v3::Response = c.api.ruma(req.clone()).await?;
            c.olm.mark_request_as_sent(id, &res).await?;
        }
        AnyOutgoingRequest::KeysQuery(req) => query_keys(c, id, req).await?,
        AnyOutgoingRequest::KeysClaim(req) => {
            let res: claim_keys::v3::Response = c.api.ruma(req.clone()).await?;
            c.olm.mark_request_as_sent(id, &res).await?;
        }
        AnyOutgoingRequest::ToDeviceRequest(req) => {
            send_to_device(c, req).await?;
            c.olm.mark_request_as_sent(id, &send_event_to_device::v3::Response::new()).await?;
        }
        AnyOutgoingRequest::SignatureUpload(req) => {
            let res: upload_signatures::v3::Response = c.api.ruma(req.clone()).await?;
            c.olm.mark_request_as_sent(id, &res).await?;
            // What was signed counts here once it's read back, and no server has to say it changed.
            let (id, query) = c.olm.query_keys_for_users(req.signed_keys.keys().map(|u| u.as_ref()));
            query_keys(c, &id, &query).await?;
        }
        AnyOutgoingRequest::RoomMessage(req) => {
            let content = serde_json::to_value(&req.content)?;
            let path = format!(
                "/_matrix/client/v3/rooms/{}/send/{}/{}",
                api::encode(req.room_id.as_str()),
                api::encode(&ruma::events::MessageLikeEventContent::event_type(&*req.content).to_string()),
                api::encode(req.txn_id.as_str())
            );
            let v = c.api.put(&path, &content).await?;
            let event_id = v["event_id"].as_str().and_then(|e| ruma::EventId::parse(e).ok()).ok_or_else(|| Error::invalid("No event id"))?;
            c.olm.mark_request_as_sent(id, &send_message_event::v3::Response::new(event_id)).await?;
        }
    }
    Ok(())
}

/// Every joined (and, where history is shared with them, invited) member: who gets the room key.
async fn recipients(c: &Client, room: &str) -> Result<(Vec<OwnedUserId>, HistoryVisibility)> {
    crate::room::members::ensure_synced(c, room).await?;
    let (users, vis) = c
        .with_room(room, |r| {
            let vis = r.rec.state_str("m.room.history_visibility", "", "history_visibility").unwrap_or_else(|| "shared".into());
            let invited_too = vis == "invited" || vis == "world_readable" || vis == "shared";
            let users: Vec<OwnedUserId> = r
                .rec
                .members()
                .filter(|(_, m)| match m["content"]["membership"].as_str() {
                    Some("join") => true,
                    Some("invite") => invited_too,
                    _ => false,
                })
                .filter_map(|(u, _)| UserId::parse(u.as_str()).ok())
                .collect();
            (users, HistoryVisibility::from(vis.as_str()))
        })
        .ok_or_else(|| Error::invalid("Unknown room"))?;
    Ok((users, vis))
}

/// Encrypts an event for a room: makes sure every member's devices are known and have the room
/// key, then encrypts. Answers the encrypted content.
pub async fn encrypt(c: &Client, room: &str, event_type: &str, content: &Value) -> Result<Value> {
    let _one = c.encrypting.lock().await;
    let room_id = RoomId::parse(room).map_err(|_| Error::invalid("Bad room id"))?;
    let (users, history_visibility) = recipients(c, room).await?;
    c.olm.update_tracked_users(users.iter().map(|u| u.as_ref())).await?;
    // Device lists first: encrypting for stale ones would leave someone out.
    send_outgoing_of(c, |r| matches!(r, AnyOutgoingRequest::KeysQuery(_))).await?;
    if let Some((id, claim)) = c.olm.get_missing_sessions(users.iter().map(|u| u.as_ref())).await? {
        let res: claim_keys::v3::Response = c.api.ruma(claim).await?;
        c.olm.mark_request_as_sent(&id, &res).await?;
    }
    let enc = c.with_room(room, |r| r.rec.state_content("m.room.encryption", "")).flatten().unwrap_or(Value::Null);
    let mut settings = EncryptionSettings { history_visibility, sharing_strategy: CollectStrategy::AllDevices, ..Default::default() };
    if let Some(ms) = enc.get("rotation_period_ms").and_then(Value::as_u64) {
        settings.rotation_period = Duration::from_millis(ms);
    }
    if let Some(n) = enc.get("rotation_period_msgs").and_then(Value::as_u64) {
        settings.rotation_period_msgs = n;
    }
    let shares = c.olm.share_room_key(&room_id, users.iter().map(|u| u.as_ref()), settings).await?;
    if !shares.is_empty() { c.runtime.keys_changed(); }
    for r in shares {
        send_to_device(c, &r).await?;
        c.olm.mark_request_as_sent(&r.txn_id, &send_event_to_device::v3::Response::new()).await?;
    }
    let raw: Raw<ruma::events::AnyMessageLikeEventContent> = Raw::from_json(serde_json::value::to_raw_value(content)?);
    let out = c.olm.encrypt_room_event_raw(&room_id, event_type, &raw).await?;
    Ok(serde_json::from_str(out.content.json().get())?)
}

pub(crate) async fn send_outgoing_of(c: &Client, pick: impl Fn(&AnyOutgoingRequest) -> bool) -> Result<()> {
    let requests = c.olm.outgoing_requests().await?;
    for r in requests.iter().filter(|r| pick(r.request())) {
        send_request(c, r).await?;
    }
    Ok(())
}

pub fn user_ids<'a>(users: impl Iterator<Item = &'a str>) -> Vec<OwnedUserId> {
    users.filter_map(|u| UserId::parse(u).ok()).collect()
}
