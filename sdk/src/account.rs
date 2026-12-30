//! Open one persisted account and attach its services. The notification extension
//! reads credentials and key state without constructing a room list or outbox.
use crate::api::{self, Api, Session};
use crate::client::{Client, Inner, RoomState, Status};
use crate::error::{Error, Result};
use crate::store::{Batch, Store};
use crate::{auth, crypto, history, rt, runtime::Runtime, signin, sync, timeline};
use serde_json::{Value, json};
use std::collections::{BTreeMap, BTreeSet};
use std::rc::Rc;

async fn save_session(store: &Store, session: &Session) -> Result<()> {
    let mut txn = Batch::default();
    txn.meta("session", session)?;
    store.commit(txn, true).await
}

fn connect_tokens(c: &Client, prefix: &str) {
    let reader = Rc::downgrade(c);
    let writer = reader.clone();
    c.api.share(api::Shared {
        lock: (!cfg!(target_arch = "wasm32")).then(|| format!("{prefix}/session.lock")),
        stored: Rc::new(move || {
            let client = reader.upgrade();
            Box::pin(async move { client.ok_or(Error::Cancelled)?.store.meta("session").await })
        }),
        save: Rc::new(move |value| {
            let client = writer.upgrade();
            Box::pin(
                async move { save_session(&client.ok_or(Error::Cancelled)?.store, &value).await },
            )
        }),
    });
}

async fn machine(
    prefix: &str,
    key: &[u8; 32],
    session: &Session,
    again: bool,
) -> Result<matrix_sdk_crypto::OlmMachine> {
    let user = ruma::UserId::parse(&session.user_id).map_err(|_| Error::invalid("Bad user id"))?;
    let device: ruma::OwnedDeviceId = session.device_id.as_str().into();
    let keys = rt::crypto_store(prefix, key).await.map_err(Error::Store)?;
    if again {
        // The server may have forgotten the device meanwhile and made it anew with the sign-in: its keys go up once more. The same ones twice
        // are nothing to it, and nobody could write to a device without.
        let store = matrix_sdk_crypto::CryptoStoreError::backend;
        if let Some(account) = keys.load_account().await? {
            let mut account = account.pickle();
            account.shared = false;
            let account = matrix_sdk_crypto::Account::from_pickle(account).map_err(store)?;
            keys.save_pending_changes(matrix_sdk_crypto::store::types::PendingChanges { account: Some(account) }).await?;
        }
    }
    Ok(matrix_sdk_crypto::OlmMachineBuilder::new(&user, &device)
        .with_crypto_store(keys)
        .build()
        .await?)
}

pub async fn open(prefix: &str, key: &[u8], live: bool) -> Result<Client> {
    let key: &[u8; 32] = key
        .try_into()
        .map_err(|_| Error::invalid("The store key must be 32 bytes"))?;
    let reservation = signin::Reservation::take();
    // One process at a time may change the encryption keys: two that each hold them in memory
    // would undo each other's changes. The app waits for the notification extension to finish the
    // message it's on; the extension only looks if the app is open.
    let lock = format!("{prefix}/engine.lock");
    #[cfg(not(target_arch = "wasm32"))]
    std::fs::create_dir_all(prefix).map_err(|e| Error::Store(e.to_string()))?;
    let keys = if live { Some(rt::lock_file(&lock).await.map_err(Error::Store)?) } else { rt::try_lock_file(&lock) };
    let store = Store::open(prefix, key).await?;
    let read = async {
        if live {
            store.import_files().await?;
        }
        let prior = store.meta::<Session>("session").await?;
        let again = prior.is_some();
        let session = match &reservation.session {
            Some(next) => {
                if prior.as_ref().is_some_and(|s| s.user_id != next.user_id) {
                    return Err(Error::invalid("This store belongs to another account"));
                }
                // Its encryption keys are that device's.
                if prior.as_ref().is_some_and(|s| s.device_id != next.device_id) {
                    return Err(Error::invalid("This store belongs to another device"));
                }
                next.clone()
            }
            None => prior.ok_or(Error::NotSignedIn)?,
        };
        let restore = async {
            if !live {
                return Ok((None, Vec::new(), timeline::send::Queue::default()));
            }
            futures_util::try_join!(
                store.meta::<(Option<String>, Option<String>)>("profile"),
                store.rooms(),
                timeline::send::load(&store)
            )
        };
        let (olm, pos, data, (profile, records, queue)) = futures_util::try_join!(
            machine(prefix, key, &session, reservation.session.is_some() && again),
            store.meta::<crate::client::SyncPos>("sync"),
            store.meta::<BTreeMap<String, Value>>("account"),
            restore
        )?;
        if reservation.session.is_some() {
            save_session(&store, &session).await?;
        }
        reservation.complete()?;
        Ok::<_, Error>((session, olm, pos, data, profile, records, queue))
    };
    let (session, olm, pos, data, profile, records, queue) = match read.await {
        Ok(all) => all,
        // Nobody's account, or one that can't be read: its files are let go of for whoever's next.
        Err(e) => {
            store.close();
            return Err(e);
        }
    };
    let restored = !records.is_empty();
    let pages = crate::pages::State::new(crate::store::pages::Reader::new(&store, &session.user_id));
    let c = Rc::new(Inner {
        pages,
        runtime: Runtime::new(),
        api: Api::new(session.clone()),
        store,
        olm: crate::client::Machine { first: olm, anew: Default::default() },
        feeds: Default::default(),
        waits: keys.is_none().then(|| (prefix.to_owned(), zeroize::Zeroizing::new(*key))).into(),
        keys: keys.into(),
        me: session.user_id,
        device: session.device_id,
        stopped: (!live).into(),
        status: Status {
            sync: "idle",
            ..Default::default()
        }
        .into(),
        sync: pos.unwrap_or_default().into(),
        account: data.unwrap_or_default().into(),
        account_writes: Default::default(),
        profile: profile.unwrap_or_default().into(),
        presence: Default::default(),
        rooms: std::cell::RefCell::new(
            records
                .into_iter()
                .map(|r| (r.id.clone(), RoomState::new(r)))
                .collect(),
        ),
        list_loaded: restored.into(),
        list: Default::default(),
        views: Default::default(),
        subscribed: Default::default(),
        media: Default::default(),
        fatal: Default::default(),
        sends: queue.into(),
        fetched: Default::default(),
        fetching: Default::default(),
        threads: Default::default(),
        watched: Default::default(),
        crypto_busy: Default::default(),
        crypto_again: Default::default(),
        qr: Default::default(),
        verification: Default::default(),
        encrypting: async_lock::Mutex::new(()),
        saving: async_lock::Mutex::new(()),
        derived: Default::default(),
        history: Default::default(),
        recovery: Default::default(),
    });
    connect_tokens(&c, prefix);
    if live {
        history::load(&c).await?;
        history::pictures::load(&c).await?;
        timeline::send::restore(&c).await?;
        let all: BTreeSet<_> = c.rooms.borrow().keys().cloned().collect();
        c.refresh(&all);
        aza_rt::info!("restored", rooms = all.len());
        c.set_status("running", true, None);
        c.emit_settings();
        c.runtime.clone().spawn(sync::run(c.clone()));
        c.runtime.clone().spawn(refresh_profile(c.clone()));
        crypto::pump(&c);
        crypto::recovery::watch(&c);
        history::start(&c);
        c.runtime.clone().spawn(crate::pages::run(c.clone()));
    }
    Ok(c)
}

/// Goes through the page's own address if this account's server answers there too. Kept, so the
/// next start does at once; and looked at again each time, so it ends when the server moves.
pub async fn use_origin(c: &Client, origin: &str) {
    let origin = origin.trim_end_matches('/').to_owned();
    if c.store.meta::<String>("via").await.ok().flatten().as_deref() == Some(&origin) {
        c.api.go_via(Some(origin.clone()));
    }
    let c = c.clone();
    c.runtime.clone().spawn(async move {
        let Some(there) = c.api.is_at(&origin).await else { return };
        c.api.go_via(there.then(|| origin.clone()));
        let mut b = Batch::default();
        if b.meta("via", &if there { origin } else { String::new() }).is_ok() {
            let _ = c.store.commit(b, false).await;
        }
    });
}

async fn refresh_profile(c: Client) {
    let before = c.profile.borrow().clone();
    let Ok(value) = c
        .api
        .get(&format!(
            "/_matrix/client/v3/profile/{}",
            api::encode(&c.me)
        ))
        .await
    else {
        return;
    };
    let updated = (
        value["displayname"].as_str().map(str::to_owned),
        value["avatar_url"].as_str().map(str::to_owned),
    );
    if updated == before || *c.profile.borrow() != before {
        return;
    }
    let mut batch = Batch::default();
    if batch.meta("profile", &updated).is_err() {
        return;
    }
    c.profile.replace(updated);
    c.emit_session();
    if let Err(e) = c.store.commit(batch, false).await {
        aza_rt::warn!("the profile wasn't stored", why = aza_rt::kind(&e));
    }
}

fn halt(c: &Inner) {
    c.stopped.set(true);
    history::stop(c);
    c.runtime.shutdown();
    crate::live::end_all(c);
}

pub fn session_ended(c: &Inner, soft: bool) {
    if c.status.borrow().sync == "terminated" {
        return;
    }
    halt(c);
    let message = if soft {
        "Your server signed you out. Sign in again."
    } else {
        "Signed out"
    };
    c.set_status("terminated", false, Some(message.into()));
    c.feeds.event("signedOut", json!({"soft":soft}).to_string());
}

pub fn close(c: &Inner) {
    halt(c);
    c.store.close();
    c.keys.take();
}

/// The same, and answers once no file of it is open any more. Whatever else the account had going has ended before.
#[cfg(not(target_arch = "wasm32"))]
pub async fn shut(c: &Inner, prefix: &str) {
    halt(c);
    history::pictures::closing(c).await;
    // What was aborted drops what it held on the next turn.
    tokio::task::yield_now().await;
    if let Err(e) = c.olm.store().close().await {
        aza_rt::warn!("the keys' store didn't close well", why = aza_rt::kind(&e));
    }
    close(c);
    rt::let_go(prefix).await;
}

/// A browser's one worker has them.
#[cfg(target_arch = "wasm32")]
pub async fn take_keys(_: &Client) -> Result<bool> {
    Ok(true)
}

/// Takes the encryption keys if whoever had them has left. Answers whether they're this process's now.
#[cfg(not(target_arch = "wasm32"))]
pub async fn take_keys(c: &Client) -> Result<bool> {
    let Some((prefix, key)) = c.waits.borrow().clone() else { return Ok(c.keys.borrow().is_some()) };
    let Some(lock) = rt::try_lock_file(&format!("{prefix}/engine.lock")) else { return Ok(false) };
    let anew = machine(&prefix, &key, &c.api.session(), false).await?;
    // Another request of this account may have been as quick.
    if c.olm.anew.set(anew).is_ok() {
        c.keys.replace(Some(lock));
        c.waits.take();
        let _ = c.olm.first.store().close().await;
    }
    Ok(true)
}

pub fn wake(c: &Client) {
    if c.stopped.get() {
        return;
    }
    c.runtime.wake();
    timeline::send::resume(c);
    crypto::pump(c);
}

pub async fn logout(c: &Inner, prefix: &str) -> Result<()> {
    halt(c);
    let session = c.api.session();
    c.api.revoke();
    #[cfg(not(target_arch = "wasm32"))]
    shut(c, prefix).await;
    #[cfg(target_arch = "wasm32")]
    {
        c.store.close();
        c.keys.take();
    }
    auth::logout(&session).await;
    crate::delete_stores(prefix).await
}
