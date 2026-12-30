//! Signing in: finding the server, then OAuth 2.0 (authorization code with PKCE, the client
//! registered dynamically) or a password.

use std::collections::BTreeMap;

use base64::Engine;
use base64::engine::general_purpose::URL_SAFE_NO_PAD;
use serde_json::{Value, json};
use sha2::{Digest, Sha256};

use zeroize::Zeroizing;

use crate::api::{self, OAuthSession, Session, TIMEOUT_MS};
use crate::error::{Error, Result};
use crate::rt;

#[derive(Clone, Debug)]
pub struct Server {
    pub homeserver: String,
    pub sliding_sync: bool,
    pub password: bool,
    pub oauth: Option<Value>,
}

#[derive(Clone, Debug)]
pub struct PendingOAuth {
    pub client_id: String,
    pub verifier: String,
    pub state: String,
    pub redirect_uri: String,
    pub device_id: String,
}

fn random(n: usize) -> String {
    let mut b = vec![0u8; n];
    getrandom::fill(&mut b).expect("random numbers");
    URL_SAFE_NO_PAD.encode(b)
}

async fn get_json(url: &str) -> Result<(u16, Value)> {
    let res = rt::http("GET", url, &[("accept", "application/json".to_owned())], None, TIMEOUT_MS).await.map_err(Error::Network)?;
    let v = serde_json::from_slice(&res.body).unwrap_or(Value::Null);
    Ok((res.status, v))
}

fn base_url(input: &str) -> String {
    let s = input.trim().trim_end_matches('/');
    if s.starts_with("http://") || s.starts_with("https://") { s.to_owned() } else { format!("https://{s}") }
}

/// Finds the homeserver behind a server name or URL, and how one signs in there.
pub async fn discover(input: &str) -> Result<Server> {
    let mut hs = base_url(input);
    // A server name: its well-known says where the homeserver is.
    if let Ok((200, wk)) = get_json(&format!("{hs}/.well-known/matrix/client")).await
        && let Some(b) = wk["m.homeserver"]["base_url"].as_str()
    {
        hs = b.trim_end_matches('/').to_owned();
    }
    let (status, versions) = get_json(&format!("{hs}/_matrix/client/versions")).await.map_err(|_| Error::invalid(format!("No Matrix server at {input}")))?;
    if status != 200 || !versions["versions"].is_array() {
        return Err(Error::invalid(format!("No Matrix server at {input}")));
    }
    let unstable: BTreeMap<String, bool> = versions["unstable_features"]
        .as_object()
        .map(|o| o.iter().map(|(k, v)| (k.clone(), v.as_bool().unwrap_or(false))).collect())
        .unwrap_or_default();
    let sliding_sync = unstable.get("org.matrix.simplified_msc3575").copied().unwrap_or(false);
    let (_, login) = get_json(&format!("{hs}/_matrix/client/v3/login")).await.unwrap_or((0, Value::Null));
    let password = login["flows"].as_array().into_iter().flatten().any(|f| f["type"] == "m.login.password");
    let mut oauth = None;
    for path in ["/_matrix/client/v1/auth_metadata", "/_matrix/client/unstable/org.matrix.msc2965/auth_metadata"] {
        if let Ok((200, m)) = get_json(&format!("{hs}{path}")).await
            && m["authorization_endpoint"].is_string()
            && m["token_endpoint"].is_string()
        {
            oauth = Some(m);
            break;
        }
    }
    Ok(Server { homeserver: hs, sliding_sync, password, oauth })
}

/// Registers this client and makes the URL to send the user to.
pub async fn start_oauth(server: &Server, redirect_uri: &str, client_uri: &str, client_name: &str, logo_uri: Option<&str>, on: Option<&str>) -> Result<(String, PendingOAuth)> {
    let meta = server.oauth.as_ref().ok_or_else(|| Error::invalid("This server doesn't offer OAuth sign-in"))?;
    let reg = meta["registration_endpoint"].as_str().ok_or_else(|| Error::invalid("This server doesn't register clients"))?;
    let mut body = json!({
        "client_name": client_name,
        "client_uri": client_uri,
        "redirect_uris": [redirect_uri],
        "application_type": "web",
        "token_endpoint_auth_method": "none",
        "grant_types": ["authorization_code", "refresh_token"],
        "response_types": ["code"],
    });
    if let Some(l) = logo_uri {
        body["logo_uri"] = l.into();
    }
    let res = rt::http("POST", reg, &[("content-type", "application/json".to_owned()), ("accept", "application/json".to_owned())], Some(&serde_json::to_vec(&body)?), TIMEOUT_MS)
        .await
        .map_err(Error::Network)?;
    if !(200..300).contains(&res.status) {
        return Err(api::server_error(res.status, &res.body, None));
    }
    let reg: Value = serde_json::from_slice(&res.body)?;
    let client_id = reg["client_id"].as_str().ok_or_else(|| Error::invalid("The server registered no client"))?.to_owned();
    let verifier = random(48);
    let challenge = URL_SAFE_NO_PAD.encode(Sha256::digest(verifier.as_bytes()));
    let state = random(16);
    let device_id: String = if let Some(on) = on { on.to_owned() } else {
        let mut b = [0u8; 10];
        getrandom::fill(&mut b).expect("random");
        b.iter().map(|x| (b'A' + x % 26) as char).collect()
    };
    let scope = format!("urn:matrix:client:api:* urn:matrix:client:device:{device_id}");
    let mut url = url::Url::parse(meta["authorization_endpoint"].as_str().unwrap_or_default()).map_err(|e| Error::invalid(e.to_string()))?;
    url.query_pairs_mut()
        .append_pair("response_type", "code")
        .append_pair("response_mode", "query")
        .append_pair("client_id", &client_id)
        .append_pair("redirect_uri", redirect_uri)
        .append_pair("scope", &scope)
        .append_pair("state", &state)
        .append_pair("code_challenge", &challenge)
        .append_pair("code_challenge_method", "S256");
    Ok((url.to_string(), PendingOAuth { client_id, verifier, state, redirect_uri: redirect_uri.to_owned(), device_id }))
}

/// Swaps the code the server sent back for tokens; answers the new session.
pub async fn finish_oauth(server: &Server, pending: &PendingOAuth, callback: &str) -> Result<Session> {
    let meta = server.oauth.as_ref().ok_or_else(|| Error::invalid("No OAuth sign-in in progress"))?;
    let url = url::Url::parse(callback).map_err(|_| Error::invalid("Not a sign-in answer"))?;
    let mut params: BTreeMap<String, String> = url.query_pairs().into_owned().collect();
    if let Some(f) = url.fragment() {
        params.extend(url::form_urlencoded::parse(f.as_bytes()).into_owned());
    }
    if let Some(err) = params.get("error") {
        let desc = params.get("error_description").cloned().unwrap_or_else(|| err.clone());
        return Err(Error::invalid(if err == "access_denied" { "Sign-in was cancelled".into() } else { desc }));
    }
    if params.get("state") != Some(&pending.state) {
        return Err(Error::invalid("That sign-in answer is for another sign-in"));
    }
    let code = params.get("code").ok_or_else(|| Error::invalid("The sign-in answer had no code"))?;
    let token_endpoint = meta["token_endpoint"].as_str().unwrap_or_default().to_owned();
    let form = url::form_urlencoded::Serializer::new(String::new())
        .append_pair("grant_type", "authorization_code")
        .append_pair("code", code)
        .append_pair("redirect_uri", &pending.redirect_uri)
        .append_pair("client_id", &pending.client_id)
        .append_pair("code_verifier", &pending.verifier)
        .finish();
    let res = rt::http(
        "POST",
        &token_endpoint,
        &[("content-type", "application/x-www-form-urlencoded".to_owned()), ("accept", "application/json".to_owned())],
        Some(form.as_bytes()),
        TIMEOUT_MS,
    )
    .await
    .map_err(Error::Network)?;
    if !(200..300).contains(&res.status) {
        return Err(api::server_error(res.status, &res.body, None));
    }
    let t: Value = serde_json::from_slice(&res.body)?;
    let access = t["access_token"].as_str().ok_or_else(|| Error::invalid("No token came back"))?.to_owned();
    let whoami = rt::http("GET", &format!("{}/_matrix/client/v3/account/whoami", server.homeserver), &[("authorization", format!("Bearer {access}"))], None, TIMEOUT_MS)
        .await
        .map_err(Error::Network)?;
    if whoami.status != 200 {
        return Err(api::server_error(whoami.status, &whoami.body, None));
    }
    let who: Value = serde_json::from_slice(&whoami.body)?;
    Ok(Session {
        homeserver: server.homeserver.clone(),
        user_id: who["user_id"].as_str().unwrap_or_default().to_owned(),
        device_id: who["device_id"].as_str().map(str::to_owned).unwrap_or_else(|| pending.device_id.clone()),
        access_token: access,
        refresh_token: t["refresh_token"].as_str().map(str::to_owned),
        expires_at: t["expires_in"].as_u64().map(|s| rt::now_ms() + s * 1000),
        oauth: Some(OAuthSession {
            issuer: meta["issuer"].as_str().unwrap_or_default().to_owned(),
            client_id: pending.client_id.clone(),
            token_endpoint,
            revocation_endpoint: meta["revocation_endpoint"].as_str().map(str::to_owned),
            account_management_uri: meta["account_management_uri"].as_str().map(str::to_owned),
        }),
    })
}

/// `on`: the device to go on with, whose session the server ended.
pub async fn login_password(server: &Server, username: &str, password: &str, device_name: &str, on: Option<&str>) -> Result<Session> {
    let identifier = if username.starts_with('@') { json!({ "type": "m.id.user", "user": username }) } else { json!({ "type": "m.id.user", "user": username.trim() }) };
    let mut body = json!({
        "type": "m.login.password",
        "identifier": identifier,
        "password": password,
        "initial_device_display_name": device_name,
        "refresh_token": true,
    });
    if let Some(on) = on {
        body["device_id"] = on.into();
    }
    let sent = Zeroizing::new(serde_json::to_vec(&body)?);
    crate::ops::wipe(&mut body);
    let res = rt::http("POST", &format!("{}/_matrix/client/v3/login", server.homeserver), &[("content-type", "application/json".to_owned())], Some(&sent), TIMEOUT_MS)
        .await
        .map_err(Error::Network)?;
    if !(200..300).contains(&res.status) {
        return Err(api::server_error(res.status, &res.body, None));
    }
    let v: Value = serde_json::from_slice(&res.body)?;
    Ok(Session {
        homeserver: server.homeserver.clone(),
        user_id: v["user_id"].as_str().unwrap_or_default().to_owned(),
        device_id: v["device_id"].as_str().unwrap_or_default().to_owned(),
        access_token: v["access_token"].as_str().ok_or_else(|| Error::invalid("No token came back"))?.to_owned(),
        refresh_token: v["refresh_token"].as_str().map(str::to_owned),
        expires_at: v["expires_in_ms"].as_u64().map(|ms| rt::now_ms() + ms),
        oauth: None,
    })
}

/// Tells the server the session is over: revokes OAuth tokens, or logs out.
pub async fn logout(session: &Session) {
    if let Some(o) = &session.oauth
        && let Some(rev) = &o.revocation_endpoint
    {
        for (token, hint) in [(Some(session.access_token.clone()), "access_token"), (session.refresh_token.clone(), "refresh_token")] {
            let Some(token) = token else { continue };
            let form = url::form_urlencoded::Serializer::new(String::new())
                .append_pair("token", &token)
                .append_pair("token_type_hint", hint)
                .append_pair("client_id", &o.client_id)
                .finish();
            let _ = rt::http("POST", rev, &[("content-type", "application/x-www-form-urlencoded".to_owned())], Some(form.as_bytes()), TIMEOUT_MS).await;
        }
        return;
    }
    let _ = rt::http(
        "POST",
        &format!("{}/_matrix/client/v3/logout", session.homeserver),
        &[("authorization", format!("Bearer {}", session.access_token)), ("content-type", "application/json".to_owned())],
        Some(b"{}"),
        TIMEOUT_MS,
    )
    .await;
}
