//! A sign-in is a sequence of intents. Only the newest network result may
//! advance it, even when discovery, a browser callback and cancel race.
use crate::{
    api::Session,
    auth,
    error::{Error, Result},
};
use serde_json::{Value, json};
use std::cell::RefCell;

#[derive(Default)]
struct Flow {
    serial: u64,
    target: Option<auth::Server>,
    challenge: Option<auth::PendingOAuth>,
    accepted: Option<Session>,
}

thread_local! { static FLOW: RefCell<Flow> = RefCell::default(); }

impl Flow {
    fn advance(&mut self) -> u64 {
        self.serial += 1;
        self.challenge = None;
        self.accepted = None;
        self.serial
    }

    fn begin(&mut self) -> Result<(u64, auth::Server)> {
        let target = self
            .target
            .clone()
            .ok_or_else(|| Error::invalid("Pick a server first"))?;
        if !target.sliding_sync {
            return Err(Error::invalid("This server doesn't support sliding sync"));
        }
        Ok((self.advance(), target))
    }
}

fn accept<T>(serial: u64, done: impl FnOnce(&mut Flow) -> T) -> Result<T> {
    FLOW.with_borrow_mut(|flow| {
        if serial != flow.serial {
            return Err(Error::Cancelled);
        }
        Ok(done(flow))
    })
}

pub async fn discover(server: &str) -> Result<Value> {
    let serial = FLOW.with_borrow_mut(|f| {
        f.target = None;
        f.advance()
    });
    let target = auth::discover(server).await?;
    accept(serial, |f| {
        let info = json!({"homeserver":target.homeserver, "supportsOAuth":target.oauth.is_some(),
            "supportsPassword":target.password, "slidingSync":target.sliding_sync});
        f.target = Some(target);
        info
    })
}

pub async fn start_oauth(
    redirect: &str,
    client: &str,
    name: &str,
    logo: Option<&str>,
) -> Result<String> {
    start_oauth_on(redirect, client, name, logo, None).await
}

/// `on`: the device to go on with, after a sign-out that was soft.
pub async fn start_oauth_on(redirect: &str, client: &str, name: &str, logo: Option<&str>, on: Option<&str>) -> Result<String> {
    let (serial, server) = FLOW.with_borrow_mut(Flow::begin)?;
    let (url, challenge) = auth::start_oauth(&server, redirect, client, name, logo, on).await?;
    accept(serial, |f| {
        f.challenge = Some(challenge);
        url
    })
}

pub fn abort_oauth() {
    FLOW.with_borrow_mut(|f| {
        f.advance();
    });
}

pub async fn finish_oauth(callback: &str) -> Result<()> {
    let (serial, server, challenge) = FLOW.with_borrow_mut(|f| -> Result<_> {
        let challenge = f
            .challenge
            .take()
            .ok_or_else(|| Error::invalid("No sign-in in progress"))?;
        let (serial, server) = f.begin()?;
        Ok((serial, server, challenge))
    })?;
    let session = auth::finish_oauth(&server, &challenge, callback).await?;
    accept(serial, |f| f.accepted = Some(session))
}

pub async fn login_password(user: &str, password: &str, device: &str) -> Result<()> {
    login_password_on(user, password, device, None).await
}

pub async fn login_password_on(user: &str, password: &str, device: &str, on: Option<&str>) -> Result<()> {
    let (serial, server) = FLOW.with_borrow_mut(Flow::begin)?;
    let session = auth::login_password(&server, user, password, device, on).await?;
    accept(serial, |f| f.accepted = Some(session))
}

/// Whose sign-in waits for its store.
#[cfg(not(target_arch = "wasm32"))]
pub fn accepted() -> Option<Value> {
    FLOW.with_borrow(|f| f.accepted.as_ref().map(|s| json!({ "userId": s.user_id, "deviceId": s.device_id, "homeserver": s.homeserver })))
}

#[cfg(target_arch = "wasm32")]
pub fn new_session_user() -> Option<String> {
    FLOW.with_borrow(|f| f.accepted.as_ref().map(|s| s.user_id.clone()))
}

/// Reserve credentials synchronously, before opening a database yields. A
/// failed or cancelled open can be retried unless another sign-in superseded it.
pub(super) struct Reservation {
    serial: u64,
    pub session: Option<Session>,
}

impl Reservation {
    pub fn take() -> Self {
        FLOW.with_borrow_mut(|f| Self {
            serial: f.serial,
            session: f.accepted.take(),
        })
    }
    pub fn complete(mut self) -> Result<()> {
        if self.session.take().is_some() {
            accept(self.serial, |_| ())?
        }
        Ok(())
    }
}

impl Drop for Reservation {
    fn drop(&mut self) {
        if let Some(s) = self.session.take() {
            let _ = accept(self.serial, |f| f.accepted = Some(s));
        }
    }
}

#[cfg(test)]
pub(super) fn fixture(session: Session) {
    FLOW.with_borrow_mut(|f| {
        f.advance();
        f.accepted = Some(session);
    });
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn late_sign_in_cannot_undo_cancellation() {
        let pending = FLOW.with_borrow_mut(Flow::advance);
        abort_oauth();
        assert!(matches!(accept(pending, |_| ()), Err(Error::Cancelled)));
    }
}
