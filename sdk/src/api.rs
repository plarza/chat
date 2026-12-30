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

/// Where the session is kept: the store, which another process may share (the iPhone app and
/// its notification extension), and the file every process locks while refreshing (none in the
/// browser, where one engine runs at a time).
///
/// A refresh token is good once: the server ends the whole session when a spent one comes back.
/// So a refresh starts from the session as last stored (another process, or an engine before
/// this one, may have refreshed since), and keeps the new tokens before any request uses them.
pub struct Shared {
    pub lock: Option<String>,
    pub stored: Rc<dyn Fn() -> futures_util::future::LocalBoxFuture<'static, Result<Option<Session>>>>,
    pub save: Rc<dyn Fn(Session) -> futures_util::future::LocalBoxFuture<'static, Result<()>>>,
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
    /// Where requests go when that's another way to the same server: the page's own address, so a
    /// browser doesn't ask for leave (a CORS preflight) before every one of them.
    via: RefCell<Option<String>>,
    session: RefCell<Session>,
    refreshing: async_lock::Mutex<()>,
    /// Bumped by each refresh: a 401 from an older token just goes again.
    generation: Cell<u64>,
    shared: RefCell<Option<Rc<Shared>>>,
    versions: RefCell<SupportedVersions>,
    /// The session is over; whether softly: everybody hears the same, whoever met it first.
    signed_out: Cell<Option<bool>>,
}

pub fn encode(s: &str) -> String {
    url::form_urlencoded::byte_serialize(s.as_bytes()).collect::<String>().replace('+', "%20")
}

/// The error a Matrix server answered with, from its status and body.
pub fn server_error(status: u16, body: &[u8], retry_after: Option<&str>) -> Error {
    let v: Value = serde_json::from_slice(body).unwrap_or(Value::Null);
    let text = |key: &str| v.get(key).and_then(Value::as_str);
    // An account server's `error` is the code, and its words are in `error_description` (RFC 6749, 5.2); a homeserver's are in `error`.
    let (errcode, message) = match (text("errcode"), text("error"), text("error_description")) {
        (None, Some(code), said) if said.is_some() || !code.contains(' ') => (code, said),
        (code, said, other) => (code.unwrap_or_default(), said.or(other)),
    };
    let (errcode, message) = (errcode.to_owned(), message.unwrap_or_default().to_owned());
    let retry_after_ms = v
        .get("retry_after_ms")
        .and_then(Value::as_u64)
        .or_else(|| retry_after.and_then(|s| s.trim().parse::<u64>().ok()).and_then(|s| s.checked_mul(1000)));
    Error::Server { status, errcode, message, retry_after_ms, body: v }
}

impl Api {
    pub fn new(session: Session) -> Rc<Self> {
        Rc::new(Self {
            hs: session.homeserver.trim_end_matches('/').to_owned(),
            via: RefCell::new(None),
            session: RefCell::new(session),
            refreshing: async_lock::Mutex::new(()),
            generation: Cell::new(0),
            shared: RefCell::new(None),
            versions: RefCell::new(SupportedVersions::from_parts(&["v1.11".to_owned()], &Default::default())),
            signed_out: Cell::new(None),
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
    /// Where the session is kept (`Shared`).
    pub fn share(&self, shared: Shared) {
        *self.shared.borrow_mut() = Some(Rc::new(shared));
    }
    pub fn set_versions(&self, versions: &[String], unstable: &std::collections::BTreeMap<String, bool>) {
        *self.versions.borrow_mut() = SupportedVersions::from_parts(versions, unstable);
    }
    /// Whether it's over, and then whether softly.
    pub fn is_signed_out(&self) -> Option<bool> {
        self.signed_out.get()
    }
    /// Stops every request from here on (sign-out).
    pub fn revoke(&self) {
        self.signed_out.set(Some(false));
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
        let url = self.url(path);
        let content_type = body.and(content_type);
        let url = &url;
        self.authed(content_type, |headers| async move { rt::http_abortable(method, url, &headers, body, timeout_ms, key).await }).await
    }

    /// Uploads `body` with progress, as any other request is sent: a stale token refreshed, a
    /// rate limit waited out. Abortable with `rt::abort(key)`.
    pub async fn upload(&self, path: &str, content_type: &str, body: &crate::media::Blob, progress: rt::Progress, timeout_ms: u64, key: &str) -> Result<rt::HttpResponse> {
        let url = self.url(path);
        self.authed(Some(content_type), |headers| {
            let progress = progress.clone();
            let url = &url;
            async move { rt::upload(url, &headers, body, progress, timeout_ms, key).await }
        })
        .await
        .map_err(|e| if matches!(&e, Error::Network(m) if m == "Cancelled") { Error::Cancelled } else { e })
    }

    fn url(&self, path: &str) -> String {
        if path.starts_with("http") { path.to_owned() } else { format!("{}{}", self.via.borrow().as_deref().unwrap_or(&self.hs), path) }
    }

    pub fn go_via(&self, origin: Option<String>) {
        self.via.replace(origin.filter(|o| *o != self.hs));
    }

    /// Whether this account's own server answers at `origin`: it knows the token, and whose it is.
    /// `None`: no answer, which says nothing.
    pub async fn is_at(&self, origin: &str) -> Option<bool> {
        self.refresh_if_expiring().await.ok()?;
        let res = rt::http("GET", &format!("{origin}/_matrix/client/v3/account/whoami"), &self.auth_headers(), None, TIMEOUT_MS).await.ok()?;
        if res.status >= 500 || res.status == 429 {
            return None;
        }
        let who: Value = serde_json::from_slice(&res.body).unwrap_or(Value::Null);
        let s = self.session.borrow();
        Some(res.status == 200 && who["user_id"] == s.user_id.as_str() && who["device_id"] == s.device_id.as_str())
    }

    /// A request whose answer is read as it comes. `None`: this server has no such thing.
    pub async fn stream(&self, path: &str, body: &[u8]) -> Result<Option<rt::Streamed>> {
        for again in [false, true] {
            if let Some(soft) = self.signed_out.get() {
                return Err(Error::SignedOut { soft });
            }
            self.refresh_if_expiring().await?;
            let mut headers = self.auth_headers();
            headers.push(("content-type", "application/json".to_owned()));
            let res = rt::stream(&self.url(path), &headers, body).await.map_err(Error::Network)?;
            match res.status {
                200 => return Ok(Some(res)),
                404 | 405 => return Ok(None),
                // An ordinary request sorts the token out, as it always does.
                401 if !again => drop(self.get("/_matrix/client/v3/account/whoami").await?),
                s => return Err(Error::Network(format!("The server answered {s}"))),
            }
        }
        Ok(None)
    }

    /// Media, from this byte on, read as it comes. The token and rate limits are sorted out as for any other request.
    #[cfg(not(target_arch = "wasm32"))]
    pub async fn arriving(&self, path: &str, from: u64) -> Result<rt::Streamed> {
        let url = self.url(path);
        let answer = RefCell::new(None);
        self.authed(None, |mut headers| {
            headers.push(("accept-encoding", "identity".to_owned()));
            if from > 0 {
                headers.push(("range", format!("bytes={from}-")));
            }
            let (url, answer) = (&url, &answer);
            async move {
                let res = rt::stream_get(url, &headers).await?;
                if (200..300).contains(&res.status) {
                    let status = res.status;
                    answer.replace(Some(res));
                    return Ok(rt::HttpResponse { status, headers: vec![], body: vec![] });
                }
                res.whole().await
            }
        })
        .await?;
        answer.take().ok_or(Error::Cancelled)
    }

    /// Runs a request with the session's token until it answers 2xx: refreshing the token
    /// before it expires and once on a 401 that says it's stale, and waiting out rate limits.
    async fn authed<'a, F, Fut>(&self, content_type: Option<&str>, mut request: F) -> Result<rt::HttpResponse>
    where
        F: FnMut(Vec<(&'static str, String)>) -> Fut + 'a,
        Fut: std::future::Future<Output = std::result::Result<rt::HttpResponse, String>> + 'a,
    {
        let mut limited = 0;
        let mut refreshed = false;
        loop {
            if let Some(soft) = self.signed_out.get() {
                return Err(Error::SignedOut { soft });
            }
            self.refresh_if_expiring().await?;
            let generation = self.generation.get();
            let mut headers = self.auth_headers();
            if let Some(ct) = content_type {
                headers.push(("content-type", ct.to_owned()));
            }
            let res = request(headers).await.map_err(Error::Network)?;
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
                        // Refused too, it's over as the server just said: for good only where it said so.
                        self.refresh(generation, body.get("soft_logout") != Some(&Value::Bool(false))).await?;
                        continue;
                    }
                    self.signed_out.set(Some(soft));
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
            self.refresh(self.generation.get(), true).await?;
        }
        Ok(())
    }

    /// Swaps the refresh token for new tokens, once for everyone who met the old one. `soft`: how the session has ended if the server won't.
    async fn refresh(&self, seen: u64, soft: bool) -> Result<()> {
        let _one = self.refreshing.lock().await;
        if self.generation.get() != seen {
            return Ok(());
        }
        let shared = self.shared.borrow().clone();
        let _turn = match shared.as_ref().and_then(|s| s.lock.as_ref()) {
            Some(lock) => Some(rt::lock_file(lock).await.map_err(Error::Store)?),
            None => None,
        };
        if let Some(s) = &shared {
            // Refreshed elsewhere since: its tokens are the live ones, and ours are spent.
            let stored = (s.stored)().await?.ok_or(Error::NotSignedIn)?;
            let ours = self.session();
            if stored.access_token != ours.access_token || stored.refresh_token != ours.refresh_token {
                *self.session.borrow_mut() = stored.clone();
                self.generation.set(self.generation.get() + 1);
                if stored.expires_at.is_none_or(|at| rt::now_ms() + 60_000 < at) {
                    return Ok(());
                }
            }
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
                    // The grant itself was refused: the session is over. Any other 400 (a proxy's,
                    // a malformed request) isn't the server saying so.
                    let refused = matches!(&e, Error::Server { errcode, .. } if matches!(errcode.as_str(), "invalid_grant" | "invalid_client" | "unauthorized_client" | "M_UNKNOWN_TOKEN"));
                    if res.status == 401 || refused {
                        self.signed_out.set(Some(soft));
                        return Err(Error::SignedOut { soft });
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
                    &self.url("/_matrix/client/v3/refresh"),
                    &[("content-type", "application/json".to_owned())],
                    Some(&body),
                    TIMEOUT_MS,
                )
                .await
                .map_err(Error::Network)?;
                if !(200..300).contains(&res.status) {
                    let e = server_error(res.status, &res.body, None);
                    if matches!(&e, Error::Server { errcode, .. } if errcode == "M_UNKNOWN_TOKEN" || errcode == "M_FORBIDDEN") {
                        self.signed_out.set(Some(soft));
                        return Err(Error::SignedOut { soft });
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
        let mut next = self.session();
        next.access_token = access;
        if refresh.is_some() {
            next.refresh_token = refresh;
        }
        next.expires_at = expires_in.map(|ms| rt::now_ms() + ms);
        // Kept before anything uses it: once the new token is used the old refresh token is
        // spent, and a store still holding it would end the session at the next start. Not
        // kept, the new tokens go unused, and the old refresh token stays good for a retry.
        if let Some(s) = &shared {
            (s.save)(next.clone()).await?;
        }
        *self.session.borrow_mut() = next;
        self.generation.set(self.generation.get() + 1);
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn whose_error_it_is() {
        let read = |body: &str| match server_error(400, body.as_bytes(), None) {
            Error::Server { errcode, message, .. } => (errcode, message),
            _ => unreachable!(),
        };
        let is = |code: &str, said: &str| (code.to_owned(), said.to_owned());
        assert_eq!(read(r#"{"errcode":"M_FORBIDDEN","error":"Not here"}"#), is("M_FORBIDDEN", "Not here"));
        assert_eq!(read(r#"{"error":"invalid_grant","error_description":"The code is not valid"}"#), is("invalid_grant", "The code is not valid"));
        assert_eq!(read(r#"{"error":"invalid_grant"}"#), is("invalid_grant", ""));
        assert_eq!(read(r#"{"error":"Something broke"}"#), is("", "Something broke"));
        assert_eq!(read("<html>"), is("", ""));
    }
}
