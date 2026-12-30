//! The engine for the browser: what the worker (src/lib/worker) calls, through wasm-bindgen.

use wasm_bindgen::prelude::*;

use crate::error::Error;

type JsResult<T> = std::result::Result<T, JsValue>;

/// Finds a server and how to sign in there.
#[wasm_bindgen]
pub async fn discover(server: String) -> JsResult<String> {
    Ok(crate::discover(&server).await?.to_string())
}

#[wasm_bindgen(js_name = startOAuth)]
pub async fn start_oauth(redirect_uri: String, client_uri: String, client_name: String, logo_uri: Option<String>) -> JsResult<String> {
    Ok(crate::start_oauth(&redirect_uri, &client_uri, &client_name, logo_uri.as_deref()).await?)
}

#[wasm_bindgen(js_name = finishOAuth)]
pub async fn finish_oauth(callback: String) -> JsResult<()> {
    Ok(crate::finish_oauth(&callback).await?)
}

#[wasm_bindgen(js_name = abortOAuth)]
pub fn abort_oauth() {
    crate::abort_oauth();
}

#[wasm_bindgen(js_name = loginPassword)]
pub async fn login_password(username: String, password: String, device_name: String) -> JsResult<()> {
    Ok(crate::login_password(&username, &password, &device_name).await?)
}

/// Whether a sign-in finished and waits for its store.
#[wasm_bindgen(js_name = hasNewSession)]
pub fn has_new_session() -> bool {
    crate::new_session_user().is_some()
}

/// The account's user id, of the sign-in waiting for its store.
#[wasm_bindgen(js_name = newSessionUser)]
pub fn new_session_user() -> Option<String> {
    crate::new_session_user()
}

/// Deletes an account's stores (its own and the crypto store).
#[wasm_bindgen(js_name = deleteStores)]
pub async fn delete_stores(prefix: String) -> JsResult<()> {
    Ok(crate::delete_stores(&prefix).await?)
}

#[wasm_bindgen]
pub struct Client {
    inner: crate::client::Client,
}

#[wasm_bindgen]
impl Client {
    /// Opens an account and starts syncing. `origin`: the page's own address.
    pub async fn open(prefix: String, key: Vec<u8>, origin: String) -> JsResult<Client> {
        let inner = crate::open(&prefix, &key, true).await?;
        crate::use_origin(&inner, &origin).await;
        Ok(Client { inner })
    }

    #[wasm_bindgen(js_name = userId)]
    pub fn user_id(&self) -> String {
        self.inner.me.clone()
    }

    #[wasm_bindgen(js_name = deviceId)]
    pub fn device_id(&self) -> String {
        self.inner.device.clone()
    }

    pub fn homeserver(&self) -> String {
        self.inner.api.hs.clone()
    }

    /// Any request of the screens', its argument and answer as JSON.
    pub async fn call(&self, method: String, arg: String) -> JsResult<String> {
        Ok(crate::call(&self.inner, &method, &arg).await?)
    }

    /// A request whose answer is a list: rows, as an update has them.
    pub async fn list(&self, method: String, arg: String) -> JsResult<js_sys::Uint8Array> {
        Ok(js_sys::Uint8Array::from(&crate::list(&self.inner, &method, &arg, true).await?[..]))
    }

    /// The same as C reads it: text in UTF-8, numbers in 64 bits (ios/core/rows.h).
    #[wasm_bindgen(js_name = listRaw)]
    pub async fn list_raw(&self, method: String, arg: String) -> JsResult<js_sys::Uint8Array> {
        Ok(js_sys::Uint8Array::from(&crate::list(&self.inner, &method, &arg, false).await?[..]))
    }

    /// A picture small, if it is on the device.
    pub async fn preview(&self, source: String) -> JsResult<Option<js_sys::Uint8Array>> {
        Ok(self.inner.pages.reader.preview(&source).await.map_err(Error::from)?.map(|b| js_sys::Uint8Array::from(&b[..])))
    }

    /// Watches a topic (`live`).
    pub fn watch(&self, topic: &str) -> JsResult<Feed> {
        Ok(Feed(std::rc::Rc::new(crate::live::Feed::open(&self.inner, topic)?)))
    }

    /// Media bytes: a thumbnail (with `width`/`height`) or the whole file. Answers
    /// `[bytes, mimetype]`.
    pub async fn media(&self, source: String, width: Option<u32>, height: Option<u32>, animated: Option<bool>, reload: Option<bool>) -> JsResult<js_sys::Array> {
        let size = match (width, height) {
            (Some(w), Some(h)) => Some((w, h, animated.unwrap_or(false))),
            _ => None,
        };
        let (bytes, mime) = crate::media(&self.inner, &source, size, reload.unwrap_or(false)).await?;
        let out = js_sys::Array::new();
        out.push(&js_sys::Uint8Array::from(bytes.as_slice()));
        out.push(&mime.map(JsValue::from).unwrap_or(JsValue::UNDEFINED));
        Ok(out)
    }

    /// Uploads bytes to the media repository: the `mxc://` URI.
    #[wasm_bindgen(js_name = uploadMedia)]
    pub async fn upload_media(&self, data: Vec<u8>, mimetype: String) -> JsResult<String> {
        Ok(crate::media::upload_bytes(&self.inner, &data, &mimetype, None, None).await?)
    }

    /// Sends a file (`args` as `OutgoingAttachment` without its bytes).
    #[wasm_bindgen(js_name = sendAttachment)]
    pub async fn send_attachment(&self, args: String, data: Vec<u8>, thumbnail: Option<Vec<u8>>) -> JsResult<()> {
        let a: serde_json::Value = serde_json::from_str(&args).map_err(Error::from)?;
        Ok(crate::ops::send_attachment(&self.inner, a, data, thumbnail).await?)
    }

    /// Wakes sync: the network came back, or the machine woke.
    pub fn wake(&self) {
        crate::wake(&self.inner);
    }

    /// Stops everything and lets go of the store (another worker takes over).
    pub fn close(&self) {
        crate::close(&self.inner);
    }

    /// Signs out: tells the server, and deletes this account's stores.
    pub async fn logout(&self, prefix: String) -> JsResult<()> {
        Ok(crate::logout(&self.inner, &prefix).await?)
    }
}

/// Something watched.
#[wasm_bindgen]
pub struct Feed(std::rc::Rc<crate::live::Feed>);

#[wasm_bindgen]
impl Feed {
    /// The next update, once there is one. Undefined once the account is closed.
    pub fn next(&self, raw: Option<bool>) -> js_sys::Promise {
        let feed = self.0.clone();
        wasm_bindgen_futures::future_to_promise(async move {
            Ok(match feed.next(!raw.unwrap_or(false)).await? {
                Some(b) => js_sys::Uint8Array::from(&b[..]).into(),
                None => JsValue::UNDEFINED,
            })
        })
    }

    /// Whoever waits for the next update hears that there is none.
    pub fn end(&self) {
        self.0.end();
    }
}

/// A blur of a small copy of a picture, to send with it.
#[wasm_bindgen]
pub fn blurhash(rgba: &[u8], width: usize, height: usize) -> Option<String> {
    crate::blurhash::encode(rgba, width, height)
}

/// The first thing the worker does with the engine.
#[wasm_bindgen(start)]
pub fn start() {
    aza_rt::start("network.aza.chat");
}
