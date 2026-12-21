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
) -> Result<matrix_sdk_crypto::OlmMachine> {
    let user = ruma::UserId::parse(&session.user_id).map_err(|_| Error::invalid("Bad user id"))?;
    let device: ruma::OwnedDeviceId = session.device_id.as_str().into();
    let keys = rt::crypto_store(prefix, key).await.map_err(Error::Store)?;
    Ok(matrix_sdk_crypto::OlmMachineBuilder::new(&user, &device)
        .with_crypto_store(keys)
        .build()
        .await?)
}

pub async fn open(prefix: &str, key: &[u8], emitter: rt::Emitter, live: bool) -> Result<Client> {
    let key: &[u8; 32] = key
        .try_into()
        .map_err(|_| Error::invalid("The store key must be 32 bytes"))?;
    let reservation = signin::Reservation::take();
    let store = Store::open(prefix, key).await?;
    let prior = store.meta::<Session>("session").await?;
    let session = match &reservation.session {
        Some(next) => {
            if prior.as_ref().is_some_and(|s| s.user_id != next.user_id) {
                return Err(Error::invalid("This store belongs to another account"));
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
        machine(prefix, key, &session),
        store.meta::<crate::client::SyncPos>("sync"),
        store.meta::<BTreeMap<String, Value>>("account"),
        restore
    )?;
    if reservation.session.is_some() {
        save_session(&store, &session).await?;
    }
    reservation.complete()?;
    let restored = !records.is_empty();
    let c = Rc::new(Inner {
        runtime: Runtime::new(),
        api: Api::new(session.clone()),
        store,
        olm,
        emitter,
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
        settings: Default::default(),
        account_writes: Default::default(),
        profile: profile.unwrap_or_default().into(),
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
        derived: Default::default(),
        spaces_json: Default::default(),
        crypto_state: Default::default(),
        history: Default::default(),
        recovery: Default::default(),
    });
    connect_tokens(&c, prefix);
    if live {
        timeline::send::restore(&c).await?;
        let all: BTreeSet<_> = c.rooms.borrow().keys().cloned().collect();
        c.refresh(&all);
        rt::info(&format!("[engine] restored {} rooms", all.len()));
        c.set_status("running", true, None);
        c.emit_settings();
        c.runtime.clone().spawn(sync::run(c.clone()));
        c.runtime.clone().spawn(refresh_profile(c.clone()));
        crypto::pump(&c);
        crypto::recovery::watch(&c);
        history::start(&c);
    }
    Ok(c)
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
        rt::warn(&format!("[profile] {e}"));
    }
}

fn halt(c: &Inner) {
    c.stopped.set(true);
    history::stop(c);
    c.runtime.shutdown();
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
    c.emit("signedOut", "event", &json!({"soft":soft}).to_string());
}

pub fn close(c: &Inner) {
    halt(c);
    c.store.close();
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
    c.store.close();
    auth::logout(&session).await;
    crate::delete_stores(prefix).await
}
