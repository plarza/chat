//! The client-server API, authenticated: every request the engine makes goes through here.
//!
//! - Tokens are refreshed before they expire, and once more on a 401 that says the token is
//!   stale. One refresh at a time: requests that meet a stale token wait for it, then go again.
//! - A rate limit is waited out (for as long as the server asks, within reason) and sent again.
//! - A token the server won't take back is the end of the session: `Error::SignedOut`.

use std::cell::{Cell, RefCell};
use std::rc::Rc;

use ruma::api::auth_scheme::{AccessToken, SendAccessToken};
use ruma::api::path_builder::VersionHistory;
use ruma::api::{IncomingResponseExt, OutgoingRequest, OutgoingRequestExt, SupportedVersions};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

use crate::error::{Error, Result};
use crate::rt;

/// How long a request may take before it counts as lost.
pub const TIMEOUT_MS: u64 = 30_000;

#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct OAuthSession {
    pub issuer: String,
    pub client_id: String,
    pub token_endpoint: String,
    #[serde(default)]
    pub revocation_endpoint: Option<String>,
    #[serde(default)]
    pub account_management_uri: Option<String>,
}

/// Told each new session (a refreshed token), to store it.
type OnSession = Rc<dyn Fn(Session)>;

/// The session as another process last stored it (the iPhone app and its notification extension
/// share one store), and the file both lock while refreshing.
pub struct Shared {
    pub lock: String,
    pub stored: Rc<dyn Fn() -> futures_util::future::LocalBoxFuture<'static, Option<Session>>>,
    /// Stores a refreshed session, before the lock is let go.
    pub save: Rc<dyn Fn(Session) -> futures_util::future::LocalBoxFuture<'static, ()>>,
}

#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct Session {
    pub homeserver: String,
    pub user_id: String,
    pub device_id: String,
    pub access_token: String,
    #[serde(default)]
    pub refresh_token: Option<String>,
    /// When the access token expires (ms since the epoch), if the server said.
    #[serde(default)]
    pub expires_at: Option<u64>,
    #[serde(default)]
    pub oauth: Option<OAuthSession>,
}

pub struct Api {
    pub hs: String,
    session: RefCell<Session>,
    refreshing: async_lock::Mutex<()>,
    /// Bumped by each refresh: a 401 from an older token just goes again.
    generation: Cell<u64>,
    on_session: RefCell<Option<OnSession>>,
    shared: RefCell<Option<Rc<Shared>>>,
    versions: RefCell<SupportedVersions>,
    signed_out: Cell<bool>,
}

pub fn encode(s: &str) -> String {
    url::form_urlencoded::byte_serialize(s.as_bytes()).collect::<String>().replace('+', "%20")
}

/// The error a Matrix server answered with, from its status and body.
pub fn server_error(status: u16, body: &[u8], retry_after: Option<&str>) -> Error {
    let v: Value = serde_json::from_slice(body).unwrap_or(Value::Null);
    let errcode = v.get("errcode").and_then(Value::as_str).unwrap_or_default().to_owned();
    let message = v
        .get("error")
        .and_then(Value::as_str)
        .or_else(|| v.get("error_description").and_then(Value::as_str))
        .unwrap_or_default()
        .to_owned();
    let retry_after_ms = v
        .get("retry_after_ms")
        .and_then(Value::as_u64)
        .or_else(|| retry_after.and_then(|s| s.trim().parse::<u64>().ok()).map(|s| s * 1000));
    let errcode = if errcode.is_empty() { v.get("error").and_then(Value::as_str).filter(|_| message.is_empty()).unwrap_or_default().to_owned() } else { errcode };
    Error::Server { status, errcode, message, retry_after_ms, body: v }
}

impl Api {
    pub fn new(session: Session) -> Rc<Self> {
        Rc::new(Self {
            hs: session.homeserver.trim_end_matches('/').to_owned(),
            session: RefCell::new(session),
            refreshing: async_lock::Mutex::new(()),
            generation: Cell::new(0),
            on_session: RefCell::new(None),
            shared: RefCell::new(None),
            versions: RefCell::new(SupportedVersions::from_parts(&["v1.11".to_owned()], &Default::default())),
            signed_out: Cell::new(false),
        })
    }

    pub fn session(&self) -> Session {
        self.session.borrow().clone()
    }
    pub fn user_id(&self) -> String {
        self.session.borrow().user_id.clone()
    }
    pub fn device_id(&self) -> String {
        self.session.borrow().device_id.clone()
    }
    pub fn token(&self) -> String {
        self.session.borrow().access_token.clone()
    }
    /// Called with the session whenever its tokens change, to persist them.
    pub fn on_session(&self, f: Rc<dyn Fn(Session)>) {
        *self.on_session.borrow_mut() = Some(f);
    }
    /// Another process shares the session: refreshes take turns with it, and take its tokens
    /// when it refreshed first (a refresh token is good once).
    pub fn share(&self, shared: Shared) {
        *self.shared.borrow_mut() = Some(Rc::new(shared));
    }
    pub fn set_versions(&self, versions: &[String], unstable: &std::collections::BTreeMap<String, bool>) {
        *self.versions.borrow_mut() = SupportedVersions::from_parts(versions, unstable);
    }
    pub fn is_signed_out(&self) -> bool {
        self.signed_out.get()
    }
    /// Stops every request from here on (sign-out).
    pub fn revoke(&self) {
        self.signed_out.set(true);
    }

    fn auth_headers(&self) -> Vec<(&'static str, String)> {
        vec![("authorization", format!("Bearer {}", self.session.borrow().access_token))]
    }

    /// A request to a client-server path, with a JSON body or none; the JSON answer.
    pub async fn json(&self, method: &str, path: &str, body: Option<&Value>) -> Result<Value> {
        let bytes = body.map(serde_json::to_vec).transpose()?;
        let res = self.send(method, path, bytes.as_deref(), Some("application/json"), TIMEOUT_MS).await?;
        if res.body.is_empty() {
            return Ok(json!({}));
        }
        Ok(serde_json::from_slice(&res.body)?)
    }

    pub async fn get(&self, path: &str) -> Result<Value> {
        self.json("GET", path, None).await
    }
    /// A GET that waits behind everything else for a connection (background reading).
    pub async fn get_low(&self, path: &str) -> Result<Value> {
        let res = self.send_abortable("GET", path, None, None, TIMEOUT_MS, "low").await?;
        if res.body.is_empty() {
            return Ok(json!({}));
        }
        Ok(serde_json::from_slice(&res.body)?)
    }
    pub async fn post(&self, path: &str, body: &Value) -> Result<Value> {
        self.json("POST", path, Some(body)).await
    }
    pub async fn put(&self, path: &str, body: &Value) -> Result<Value> {
        self.json("PUT", path, Some(body)).await
    }
    pub async fn delete(&self, path: &str) -> Result<Value> {
        self.json("DELETE", path, None).await
    }

    /// Sends a request and answers with a 2xx response: refreshing the token, and waiting out
    /// rate limits, as needed.
    pub async fn send(&self, method: &str, path: &str, body: Option<&[u8]>, content_type: Option<&str>, timeout_ms: u64) -> Result<rt::HttpResponse> {
        self.send_abortable(method, path, body, content_type, timeout_ms, "").await
    }

    /// The same, abortable with `rt::abort(key)` (the sync long-poll).
    pub async fn send_abortable(&self, method: &str, path: &str, body: Option<&[u8]>, content_type: Option<&str>, timeout_ms: u64, key: &str) -> Result<rt::HttpResponse> {
        let url = if path.starts_with("http") { path.to_owned() } else { format!("{}{}", self.hs, path) };
        let mut limited = 0;
        let mut refreshed = false;
        loop {
            if self.signed_out.get() {
                return Err(Error::SignedOut { soft: false });
            }
            self.refresh_if_expiring().await?;
            let generation = self.generation.get();
            let mut headers = self.auth_headers();
            if body.is_some()
                && let Some(ct) = content_type
            {
                headers.push(("content-type", ct.to_owned()));
            }
            let res = rt::http_abortable(method, &url, &headers, body, timeout_ms, key).await.map_err(Error::Network)?;
            if (200..300).contains(&res.status) {
                return Ok(res);
            }
            let err = server_error(res.status, &res.body, res.header("retry-after"));
            match (&err, res.status) {
                (Error::Server { errcode, body, .. }, 401) if errcode == "M_UNKNOWN_TOKEN" => {
                    if self.generation.get() != generation {
                        continue; // another request refreshed meanwhile
                    }
                    let soft = body.get("soft_logout").and_then(Value::as_bool).unwrap_or(false);
                    if !refreshed && self.session.borrow().refresh_token.is_some() {
                        refreshed = true;
                        self.refresh(generation).await?;
                        continue;
                    }
                    self.signed_out.set(true);
                    return Err(Error::SignedOut { soft });
                }
                (Error::Server { retry_after_ms, .. }, 429) if limited < 3 => {
                    limited += 1;
                    rt::sleep(retry_after_ms.unwrap_or(2_000 * limited).min(30_000)).await;
                    continue;
                }
                _ => return Err(err),
            }
        }
    }

    async fn refresh_if_expiring(&self) -> Result<()> {
        let (expires, has_refresh) = {
            let s = self.session.borrow();
            (s.expires_at, s.refresh_token.is_some())
        };
        if has_refresh
            && let Some(at) = expires
            && rt::now_ms() + 60_000 > at
        {
            self.refresh(self.generation.get()).await?;
        }
        Ok(())
    }

    /// Swaps the refresh token for new tokens, once for everyone who met the old one.
    async fn refresh(&self, seen: u64) -> Result<()> {
        let _one = self.refreshing.lock().await;
        if self.generation.get() != seen {
            return Ok(());
        }
        let shared = self.shared.borrow().clone();
        let _turn = match &shared {
            Some(s) => Some(rt::lock_file(&s.lock).await.map_err(Error::Store)?),
            None => None,
        };
        if let Some(s) = &shared
            && let Some(stored) = (s.stored)().await
            && stored.access_token != self.token()
            && stored.expires_at.is_none_or(|at| rt::now_ms() + 60_000 < at)
        {
            *self.session.borrow_mut() = stored;
            self.generation.set(self.generation.get() + 1);
            return Ok(());
        }
        let session = self.session();
        let Some(refresh_token) = session.refresh_token.clone() else {
            return Err(Error::SignedOut { soft: true });
        };
        let answer = match &session.oauth {
            Some(o) => {
                let form = url::form_urlencoded::Serializer::new(String::new())
                    .append_pair("grant_type", "refresh_token")
                    .append_pair("refresh_token", &refresh_token)
                    .append_pair("client_id", &o.client_id)
                    .finish();
                let res = rt::http(
                    "POST",
                    &o.token_endpoint,
                    &[("content-type", "application/x-www-form-urlencoded".to_owned()), ("accept", "application/json".to_owned())],
                    Some(form.as_bytes()),
                    TIMEOUT_MS,
                )
                .await
                .map_err(Error::Network)?;
                if !(200..300).contains(&res.status) {
                    let e = server_error(res.status, &res.body, None);
                    // The grant itself was refused: the session is over.
                    if res.status == 400 || res.status == 401 {
                        self.signed_out.set(true);
                        return Err(Error::SignedOut { soft: true });
                    }
                    return Err(e);
                }
                let v: Value = serde_json::from_slice(&res.body)?;
                (
                    v["access_token"].as_str().map(str::to_owned),
                    v["refresh_token"].as_str().map(str::to_owned),
                    v["expires_in"].as_u64().map(|s| s * 1000),
                )
            }
            None => {
                let body = serde_json::to_vec(&json!({ "refresh_token": refresh_token }))?;
                let res = rt::http(
                    "POST",
                    &format!("{}/_matrix/client/v3/refresh", self.hs),
                    &[("content-type", "application/json".to_owned())],
                    Some(&body),
                    TIMEOUT_MS,
                )
                .await
                .map_err(Error::Network)?;
                if !(200..300).contains(&res.status) {
                    let e = server_error(res.status, &res.body, None);
                    if res.status == 401 || res.status == 403 {
                        self.signed_out.set(true);
                        return Err(Error::SignedOut { soft: true });
                    }
                    return Err(e);
                }
                let v: Value = serde_json::from_slice(&res.body)?;
                (
                    v["access_token"].as_str().map(str::to_owned),
                    v["refresh_token"].as_str().map(str::to_owned),
                    v["expires_in_ms"].as_u64(),
                )
            }
        };
        let (Some(access), refresh, expires_in) = answer else {
            return Err(Error::invalid("The server's token refresh had no token"));
        };
        let next = {
            let mut s = self.session.borrow_mut();
            s.access_token = access;
            if refresh.is_some() {
                s.refresh_token = refresh;
            }
            s.expires_at = expires_in.map(|ms| rt::now_ms() + ms);
            s.clone()
        };
        self.generation.set(self.generation.get() + 1);
        if let Some(s) = &shared {
            (s.save)(next).await;
            return Ok(());
        }
        let persist = self.on_session.borrow().clone();
        if let Some(f) = persist {
            f(next);
        }
        Ok(())
    }

    /// A ruma request (the crypto machine's), through the same path as every other.
    pub async fn ruma<R>(&self, request: R) -> Result<R::IncomingResponse>
    where
        R: OutgoingRequest<Authentication = AccessToken, PathBuilder = VersionHistory> + Clone,
    {
        let versions = self.versions.borrow().clone();
        let token = self.token();
        let http: http::Request<Vec<u8>> = request
            .try_into_http_request(&self.hs, SendAccessToken::IfRequired(&token), std::borrow::Cow::Owned(versions))
            .map_err(|e| Error::invalid(e.to_string()))?;
        let method = http.method().as_str().to_owned();
        let path = http.uri().path_and_query().map(|p| p.as_str().to_owned()).unwrap_or_default();
        let body = http.body();
        let res = self
            .send(&method, &path, if method == "GET" { None } else { Some(body.as_slice()) }, Some("application/json"), TIMEOUT_MS)
            .await?;
        let response = http::Response::builder().status(res.status).body(res.body.as_slice()).map_err(|e| Error::invalid(e.to_string()))?;
        R::IncomingResponse::try_from_http_response(response).map_err(|e| Error::invalid(e.to_string()))
    }
}
