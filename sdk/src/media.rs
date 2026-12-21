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
use crate::timeline::send::Echo;
use crate::{api, rt};

/// A file to upload with a send.
pub struct Upload {
    pub local_id: String,
    pub data: Arc<Vec<u8>>,
    pub mimetype: String,
    pub filename: String,
    pub thumbnail: Option<(Arc<Vec<u8>>, String)>,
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

pub type Fetched = (Arc<Vec<u8>>, Option<String>);
type Pending = WeakShared<LocalBoxFuture<'static, Result<Fetched>>>;

/// A worker can serve successive accounts. Each store owns its own eviction
/// order and shares downloads only between callers on that account.
#[derive(Default)]
pub struct Cache {
    inflight: RefCell<HashMap<String, Pending>>,
    index: RefCell<Option<std::collections::VecDeque<(String, u64)>>>,
}

async fn fetch(c: &Client, mxc: &str, size: Option<(u32, u32, bool)>) -> Result<Fetched> {
    let (server, id) = mxc_parts(mxc)?;
    let path = match size {
        Some((w, h, animated)) => format!(
            "/_matrix/client/v1/media/thumbnail/{}/{}?width={w}&height={h}&method=scale{}",
            api::encode(server),
            api::encode(id),
            if animated { "&animated=true" } else { "" }
        ),
        None => format!("/_matrix/client/v1/media/download/{}/{}", api::encode(server), api::encode(id)),
    };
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
    Ok((Arc::new(res.body), mime))
}

/// What the media cache keeps: its entries, oldest first, with their sizes.
const CACHE_BYTES: u64 = 256 * 1024 * 1024;
const CACHE_ITEM: usize = 16 * 1024 * 1024;

async fn index(c: &Client) {
    if c.media.index.borrow().is_some() {
        return;
    }
    let loaded: Vec<(String, u64)> = c.store.meta("media_index").await.ok().flatten().unwrap_or_default();
    c.media.index.borrow_mut().get_or_insert_with(|| loaded.into());
}

/// Media seen before, from this device's store: a reload shows it without the network.
async fn cached(c: &Client, key: &str) -> Option<Fetched> {
    let mut raw = c.store.media(key).await.ok().flatten()?;
    let n = *raw.first()? as usize;
    let mime = std::str::from_utf8(raw.get(1..1 + n)?).ok().filter(|m| !m.is_empty()).map(str::to_owned);
    raw.drain(..1 + n);
    Some((Arc::new(raw), mime))
}

/// Keeps fetched media, the oldest going once the cache is full.
async fn keep(c: &Client, key: String, bytes: Arc<Vec<u8>>, mime: Option<String>) {
    index(c).await;
    let mut batch = crate::store::Batch::default();
    {
        let mut i = c.media.index.borrow_mut();
        let idx = i.as_mut().expect("loaded above");
        idx.retain(|(k, _)| *k != key);
        if bytes.len() > CACHE_ITEM {
            batch.del_media(&key);
        } else {
            let m = mime.filter(|m| m.len() <= u8::MAX as usize).unwrap_or_default();
            let mut raw = Vec::with_capacity(1 + m.len() + bytes.len());
            raw.push(m.len() as u8);
            raw.extend_from_slice(m.as_bytes());
            raw.extend_from_slice(&bytes);
            idx.push_back((key.clone(), raw.len() as u64));
            let mut total: u64 = idx.iter().map(|(_, s)| s).sum();
            while total > CACHE_BYTES && idx.len() > 1 {
                let (k, size) = idx.pop_front().expect("not empty");
                total -= size;
                batch.del_media(&k);
            }
            if batch.media(&key, Arc::new(raw)).is_err() {
                return;
            }
        }
        if batch.meta("media_index", idx).is_err() {
            return;
        }
    }
    let _ = c.store.commit(batch, false).await;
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
    let key = format!("{source}|{size:?}");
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
                if !reload && let Some(hit) = cached(&owner, &entry).await {
                    return Ok(hit);
                }
                let got = load_from(&owner, &src, size).await?;
                if reload {
                    // Complete replacement before a subsequent open can see
                    // the damaged entry again, even for an uncacheable movie.
                    keep(&owner, entry, got.0.clone(), got.1.clone()).await;
                } else if got.0.len() <= CACHE_ITEM {
                    let (bytes, mime) = got.clone();
                    let runtime = owner.runtime.clone();
                    runtime.spawn(async move { keep(&owner, entry, bytes, mime).await });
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
        let mut info_json = file.clone();
        if let Some(o) = info_json.as_object_mut() {
            o.remove("url");
            o.remove("mimetype");
        }
        let info: MediaEncryptionInfo = serde_json::from_value(info_json).map_err(|e| Error::invalid(format!("Bad file keys: {e}")))?;
        let mut reader = std::io::Cursor::new(cipher.as_slice());
        let mut d = AttachmentDecryptor::new(&mut reader, info).map_err(|e| Error::Crypto(e.to_string()))?;
        let mut out = Vec::with_capacity(cipher.len());
        d.read_to_end(&mut out).map_err(|e| Error::Crypto(format!("The file doesn't decrypt: {e}")))?;
        return Ok((Arc::new(out), file["mimetype"].as_str().map(str::to_owned)));
    }
    let url = src["url"].as_str().ok_or_else(|| Error::invalid("No media there"))?;
    fetch(c, url, size).await
}

/// Uploads bytes to the media repository; answers the `mxc://` URI.
pub async fn upload_bytes(c: &Client, data: &[u8], mimetype: &str, filename: Option<&str>, progress: Option<(rt::Progress, &str)>) -> Result<String> {
    let mut path = "/_matrix/media/v3/upload".to_owned();
    if let Some(f) = filename {
        path.push_str(&format!("?filename={}", api::encode(f)));
    }
    let res = match progress {
        Some((p, key)) => c.api.upload(&path, mimetype, data, p, 600_000, key).await?,
        None => c.api.send("POST", &path, Some(data), Some(mimetype), 600_000).await?,
    };
    let v: Value = serde_json::from_slice(&res.body)?;
    v["content_uri"].as_str().map(str::to_owned).ok_or_else(|| Error::invalid("The server's answer had no URI"))
}

fn encrypt(data: &[u8]) -> Result<(Vec<u8>, Value)> {
    let mut reader = std::io::Cursor::new(data);
    let mut enc = AttachmentEncryptor::new(&mut reader);
    let mut out = Vec::with_capacity(data.len());
    enc.read_to_end(&mut out).map_err(|e| Error::Crypto(e.to_string()))?;
    let info = serde_json::to_value(enc.finish())?;
    Ok((out, info))
}

/// Uploads a send's file (and thumbnail), encrypted in an encrypted room; answers the content
/// with them in.
pub async fn upload_for_send(c: &Client, echo: &Echo, up: &Rc<Upload>) -> Result<Value> {
    let encrypted = c.with_room(&echo.room, |r| r.rec.is_encrypted()).unwrap_or(false);
    let total = up.size();
    let thumb_len = up.thumbnail.as_ref().map(|t| t.0.len() as u64).unwrap_or(0);
    let (cc, id, local) = (c.clone(), echo.id.clone(), up.local_id.clone());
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
        let progress = json!({ "current": done, "total": total });
        cc.emit(&format!("upload:{local}"), "event", &progress.to_string());
        crate::timeline::upload_progress(&cc, &room, &id, &progress);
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
