//! Media: authenticated downloads (Matrix v1.11), encrypted attachments, and uploads with
//! progress. Downloads of the same thing at the same time share one request.

use std::cell::{Cell, RefCell};
use std::collections::HashMap;
use std::io::Read;
use std::rc::Rc;
use std::sync::Arc;

use futures_util::future::{FutureExt, LocalBoxFuture, WeakShared};
use matrix_sdk_crypto::{AttachmentDecryptor, AttachmentEncryptor, MediaEncryptionInfo};
use serde_json::{Value, json};

use crate::client::Client;
use crate::error::{Error, Result};
use crate::store::MEDIA_ITEM;
use crate::timeline::send::Echo;
use crate::{api, rt};

/// Bytes that are handed on and never copied: the engine's own, or somebody else's who hears when they've been let go of.
#[derive(Clone)]
pub struct Blob(Arc<dyn AsRef<[u8]> + Send + Sync>);

impl Blob {
    pub fn of(owner: impl AsRef<[u8]> + Send + Sync + 'static) -> Blob {
        Blob(Arc::new(owner))
    }
    pub fn as_slice(&self) -> &[u8] {
        (*self.0).as_ref()
    }
}

impl std::ops::Deref for Blob {
    type Target = [u8];
    fn deref(&self) -> &[u8] {
        self.as_slice()
    }
}

impl AsRef<[u8]> for Blob {
    fn as_ref(&self) -> &[u8] {
        self.as_slice()
    }
}

impl From<Vec<u8>> for Blob {
    fn from(bytes: Vec<u8>) -> Blob {
        Blob::of(bytes)
    }
}

/// A file to upload with a send.
pub struct Upload {
    pub local_id: String,
    pub data: Blob,
    pub mimetype: String,
    pub filename: String,
    pub thumbnail: Option<(Blob, String)>,
    pub cancelled: Cell<bool>,
}

impl std::fmt::Debug for Upload {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "Upload({})", self.local_id)
    }
}

impl Upload {
    pub fn size(&self) -> u64 {
        (self.data.len() + self.thumbnail.as_ref().map(|t| t.0.len()).unwrap_or(0)) as u64
    }
    pub fn cancel(&self) {
        self.cancelled.set(true);
        rt::abort(&self.abort_key());
    }
    /// Its request's key, to abort it with.
    pub fn abort_key(&self) -> String {
        format!("upload:{}", self.local_id)
    }
}

fn mxc_parts(mxc: &str) -> Result<(&str, &str)> {
    let rest = mxc.strip_prefix("mxc://").ok_or_else(|| Error::invalid("Not an mxc:// URI"))?;
    let (server, id) = rest.split_once('/').ok_or_else(|| Error::invalid("Not an mxc:// URI"))?;
    if server.is_empty() || id.is_empty() || id.contains('/') {
        return Err(Error::invalid("Not an mxc:// URI"));
    }
    Ok((server, id))
}

pub type Fetched = (Blob, Option<String>);
type Pending = WeakShared<LocalBoxFuture<'static, Result<Fetched>>>;

/// Downloads under way, shared by everyone on the account who asks for the same thing.
#[derive(Default)]
pub struct Cache {
    inflight: RefCell<HashMap<String, Pending>>,
}

/// Where the server has it: whole, or a thumbnail.
pub fn path_of(mxc: &str, size: Option<(u32, u32, bool)>) -> Result<String> {
    let (server, id) = mxc_parts(mxc)?;
    Ok(match size {
        Some((w, h, animated)) => format!(
            "/_matrix/client/v1/media/thumbnail/{}/{}?width={w}&height={h}&method=scale{}",
            api::encode(server),
            api::encode(id),
            if animated { "&animated=true" } else { "" }
        ),
        None => format!("/_matrix/client/v1/media/download/{}/{}", api::encode(server), api::encode(id)),
    })
}

/// What it's called in the store.
pub fn kept_as(source: &str, size: Option<(u32, u32, bool)>) -> String {
    format!("{source}|{size:?}")
}

/// An encrypted file's keys, without what else its description says.
pub fn keys_of(file: &Value) -> Value {
    let mut keys = file.clone();
    if let Some(o) = keys.as_object_mut() {
        o.remove("url");
        o.remove("mimetype");
    }
    keys
}

async fn fetch(c: &Client, mxc: &str, size: Option<(u32, u32, bool)>) -> Result<Fetched> {
    let path = path_of(mxc, size)?;
    // A server sheds load rather than queue it (vmhs makes so many thumbnails at once and answers
    // the rest 503): asked again, a little later each time, rather than left as a blank.
    // Api::authed already exhausts Retry-After on 429. Retrying a whole
    // rate-limited request here would multiply that budget for every tile.
    let mut attempt = 0u32;
    let res = loop {
        match c.api.send("GET", &path, None, None, 120_000).await {
            Err(e) if (attempt < 6 && matches!(e.status(), Some(502..=504)))
                || (attempt < 2 && matches!(&e, Error::Network(_))) => {
                let mut jitter = [0u8; 1];
                let _ = getrandom::fill(&mut jitter);
                rt::sleep(300 * (1 << attempt) + jitter[0] as u64).await;
                attempt += 1;
            }
            other => break other?,
        }
    };
    let mime = res.header("content-type").map(str::to_owned);
    Ok((res.body.into(), mime))
}

/// A media reference's bytes (and type): a thumbnail at `size`, or the whole file.
pub async fn load(c: &Client, source: &str, size: Option<(u32, u32, bool)>, reload: bool) -> Result<Fetched> {
    let src: Value = serde_json::from_str(source).unwrap_or_else(|_| json!({ "url": source }));
    if src.get("local").is_some() {
        return load_from(c, &src, None).await;
    }
    // The server cannot scale encrypted media. Both clients decode the same
    // original at different display sizes. Keep supplied thumbnails distinct
    // by using the entire source descriptor (including its keys) as identity.
    let size = if src.get("file").is_some() { None } else { size };
    let key = kept_as(source, size);
    let fut = {
        let mut downloads = c.media.inflight.borrow_mut();
        if let Some(current) = downloads.get(&key).and_then(Pending::upgrade) {
            current
        } else {
            // Share the store read, decryption and cache write as well as the
            // network request. Keep the original error type for all callers.
            let (owner, entry) = (c.clone(), key.clone());
            let next = async move {
                // A user-initiated retry after decoding failed must reach the
                // server, even if the truncated response was cached as HTTP 200.
                if !reload && let Ok(Some((bytes, mime))) = owner.store.media(&entry).await {
                    return Ok((bytes.into(), mime));
                }
                let got = load_from(&owner, &src, size).await?;
                if reload || got.0.len() <= MEDIA_ITEM {
                    // Finish the cache transaction before dropping the shared
                    // request. Closing the engine can cancel a detached write,
                    // and a racing retry could otherwise restore stale bytes.
                    // An oversized replacement still evicts the damaged copy.
                    let _ = owner.store.keep_media(&entry, got.0.clone(), got.1.clone()).await;
                }
                Ok(got)
            }.boxed_local().shared();
            downloads.insert(key.clone(), next.downgrade().expect("new download"));
            next
        }
    };
    let out = fut.clone().await;
    let mut downloads = c.media.inflight.borrow_mut();
    if downloads.get(&key).and_then(Pending::upgrade).is_some_and(|current| current.ptr_eq(&fut)) {
        downloads.remove(&key);
    }
    out
}

async fn load_from(c: &Client, src: &Value, size: Option<(u32, u32, bool)>) -> Result<Fetched> {
    if let Some(local) = src["local"].as_str() {
        // The queue already owns the bytes, including after a restart.
        let queue = c.sends.borrow();
        let (id, thumbnail) = local.strip_suffix("#thumb").map_or((local, false), |id| (id, true));
        let file = queue.echoes.iter().filter_map(|e| e.upload.as_ref()).find(|u| u.local_id == id);
        let bytes = file.and_then(|u| if thumbnail { u.thumbnail.clone() } else { Some((u.data.clone(), u.mimetype.clone())) });
        return bytes.map(|(data, mime)| (data, Some(mime))).ok_or_else(|| Error::invalid("That file has gone"));
    }
    if let Some(file) = src.get("file") {
        let url = file["url"].as_str().ok_or_else(|| Error::invalid("An encrypted file without a URL"))?;
        let (cipher, _) = fetch(c, url, None).await?;
        let info: MediaEncryptionInfo = serde_json::from_value(keys_of(file)).map_err(|e| Error::invalid(format!("Bad file keys: {e}")))?;
        let mut reader = std::io::Cursor::new(cipher.as_slice());
        let mut d = AttachmentDecryptor::new(&mut reader, info).map_err(|e| Error::Crypto(e.to_string()))?;
        let mut out = Vec::with_capacity(cipher.len());
        d.read_to_end(&mut out).map_err(|e| Error::Crypto(format!("The file doesn't decrypt: {e}")))?;
        return Ok((out.into(), file["mimetype"].as_str().map(str::to_owned)));
    }
    let url = src["url"].as_str().ok_or_else(|| Error::invalid("No media there"))?;
    fetch(c, url, size).await
}

/// A picture for a small one to be made of: `side` long where the server can make it that, or
/// the whole file. Not kept: only what's made of it is.
pub async fn small(c: &Client, source: &str, side: u32) -> Result<Blob> {
    let src: Value = serde_json::from_str(source).unwrap_or_else(|_| json!({ "url": source }));
    let size = src.get("file").is_none().then_some((side, side, false));
    Ok(load_from(c, &src, size).await?.0)
}

/// Uploads bytes to the media repository; answers the `mxc://` URI. With progress they go out as they are, without a copy.
pub async fn upload_bytes(c: &Client, data: &(impl Sent + ?Sized), mimetype: &str, filename: Option<&str>, progress: Option<(rt::Progress, &str)>) -> Result<String> {
    let mut path = "/_matrix/media/v3/upload".to_owned();
    if let Some(f) = filename {
        path.push_str(&format!("?filename={}", api::encode(f)));
    }
    let res = match progress {
        Some((p, key)) => c.api.upload(&path, mimetype, &data.blob(), p, 600_000, key).await?,
        None => c.api.send("POST", &path, Some(data.bytes()), Some(mimetype), 600_000).await?,
    };
    let v: Value = serde_json::from_slice(&res.body)?;
    v["content_uri"].as_str().map(str::to_owned).ok_or_else(|| Error::invalid("The server's answer had no URI"))
}

/// What can be uploaded.
pub trait Sent {
    fn bytes(&self) -> &[u8];
    fn blob(&self) -> Blob;
}

impl Sent for Blob {
    fn bytes(&self) -> &[u8] {
        self
    }
    fn blob(&self) -> Blob {
        self.clone()
    }
}

impl Sent for Vec<u8> {
    fn bytes(&self) -> &[u8] {
        self
    }
    fn blob(&self) -> Blob {
        self.clone().into()
    }
}

fn encrypt(data: &[u8]) -> Result<(Blob, Value)> {
    let mut reader = std::io::Cursor::new(data);
    let mut enc = AttachmentEncryptor::new(&mut reader);
    let mut out = Vec::with_capacity(data.len());
    enc.read_to_end(&mut out).map_err(|e| Error::Crypto(e.to_string()))?;
    let info = serde_json::to_value(enc.finish())?;
    Ok((out.into(), info))
}

/// Uploads a send's file (and thumbnail), encrypted in an encrypted room; answers the content
/// with them in.
pub async fn upload_for_send(c: &Client, echo: &Echo, up: &Rc<Upload>, encrypted: bool) -> Result<Value> {
    let total = up.size();
    let thumb_len = up.thumbnail.as_ref().map(|t| t.0.len() as u64).unwrap_or(0);
    let (cc, id) = (c.clone(), echo.id.clone());
    let report = move |sent: u64| {
        let done = sent.min(total);
        let room = {
            let mut sends = cc.sends.borrow_mut();
            let Some(e) = sends.echoes.iter_mut().find(|e| e.id == id) else { return };
            if e.state != crate::timeline::send::State::Sending || e.progress == Some((done, total)) {
                return;
            }
            e.progress = Some((done, total));
            e.room.clone()
        };
        crate::timeline::upload_progress(&cc, &room, &id, (done, total));
    };
    let report = Rc::new(report);
    let key = up.abort_key();
    let mut content = echo.content.clone();

    let mut thumb_source: Option<Value> = None;
    if let Some((bytes, mime)) = &up.thumbnail {
        let r = report.clone();
        let f: rt::Progress = Rc::new(move |sent: u64| r(sent));
        thumb_source = Some(if encrypted {
            let (cipher, mut info) = encrypt(bytes)?;
            let url = upload_bytes(c, &cipher, "application/octet-stream", None, Some((f, &key))).await?;
            info["url"] = url.into();
            json!({ "file": info })
        } else {
            json!({ "url": upload_bytes(c, bytes, mime, None, Some((f, &key))).await? })
        });
    }
    if up.cancelled.get() {
        return Err(Error::Cancelled);
    }
    let r = report.clone();
    let f: rt::Progress = Rc::new(move |sent: u64| r(thumb_len + sent));
    let main = if encrypted {
        let (cipher, mut info) = encrypt(&up.data)?;
        let url = upload_bytes(c, &cipher, "application/octet-stream", None, Some((f, &key))).await?;
        info["url"] = url.into();
        json!({ "file": info })
    } else {
        json!({ "url": upload_bytes(c, &up.data, &up.mimetype, Some(&up.filename), Some((f, &key))).await? })
    };
    report(total);
    if let Some(o) = content.as_object_mut() {
        if let Some(file) = main.get("file") {
            o.insert("file".into(), file.clone());
        } else {
            o.insert("url".into(), main["url"].clone());
        }
    }
    if let Some(t) = thumb_source {
        let info = content.as_object_mut().and_then(|o| o.get_mut("info")).and_then(Value::as_object_mut);
        if let Some(info) = info {
            if let Some(file) = t.get("file") {
                info.insert("thumbnail_file".into(), file.clone());
            } else {
                info.insert("thumbnail_url".into(), t["url"].clone());
            }
        }
    }
    Ok(content)
}
