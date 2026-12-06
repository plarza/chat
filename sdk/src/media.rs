//! Media: authenticated downloads (Matrix v1.11), encrypted attachments, and uploads with
//! progress. Downloads of the same thing at the same time share one request.

use std::cell::{Cell, RefCell};
use std::collections::HashMap;
use std::io::Read;
use std::rc::Rc;

use futures_util::future::{FutureExt, LocalBoxFuture, Shared};
use matrix_sdk_crypto::{AttachmentDecryptor, AttachmentEncryptor, MediaEncryptionInfo};
use serde_json::{Value, json};
use wasm_bindgen::prelude::*;

use crate::client::Client;
use crate::error::{Error, Result};
use crate::timeline::send::Echo;
use crate::{api, js};

/// A file to upload with a send.
pub struct Upload {
    pub local_id: String,
    pub data: Rc<Vec<u8>>,
    pub mimetype: String,
    pub filename: String,
    pub thumbnail: Option<(Rc<Vec<u8>>, String)>,
    pub cancelled: Cell<bool>,
    pub progress: RefCell<Option<js_sys::Function>>,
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
        if let Some(f) = self.progress.borrow().as_ref() {
            js::cancel_upload(f);
        }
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

pub type Fetched = (Rc<Vec<u8>>, Option<String>);
type Pending = Shared<LocalBoxFuture<'static, std::result::Result<Fetched, String>>>;

/// A file being sent, shown from here until it's uploaded: (bytes, mimetype).
type LocalFile = (Rc<Vec<u8>>, String);

thread_local! {
    static INFLIGHT: RefCell<HashMap<String, Pending>> = RefCell::new(HashMap::new());
    static LOCAL: RefCell<HashMap<String, LocalFile>> = RefCell::new(HashMap::new());
}

/// Keeps a file this device is sending, to show before it's uploaded.
pub fn keep_local(id: &str, bytes: Rc<Vec<u8>>, mimetype: &str) {
    LOCAL.with(|l| l.borrow_mut().insert(id.to_owned(), (bytes, mimetype.to_owned())));
}

pub fn forget_local(id: &str) {
    LOCAL.with(|l| {
        let mut l = l.borrow_mut();
        l.remove(id);
        l.remove(&format!("{id}#thumb"));
    });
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
    let mut attempt = 0u32;
    let res = loop {
        match c.api.send("GET", &path, None, None, 120_000).await {
            Err(e) if attempt < 6 && matches!(e.status(), Some(503) | Some(502) | Some(504) | Some(429)) || matches!(&e, Error::Network(_)) && attempt < 2 => {
                let mut jitter = [0u8; 1];
                let _ = getrandom::fill(&mut jitter);
                js::sleep(300 * (1 << attempt) + jitter[0] as u64).await;
                attempt += 1;
            }
            other => break other?,
        }
    };
    let mime = res.header("content-type").map(str::to_owned);
    Ok((Rc::new(res.body), mime))
}

/// One download, shared by everyone who asks for it while it's going.
async fn fetch_shared(c: &Client, mxc: &str, size: Option<(u32, u32, bool)>) -> Result<Fetched> {
    let key = format!("{mxc}|{size:?}");
    let fut = INFLIGHT.with(|m| {
        m.borrow_mut()
            .entry(key.clone())
            .or_insert_with(|| {
                let (c, mxc) = (c.clone(), mxc.to_owned());
                async move { fetch(&c, &mxc, size).await.map_err(|e| e.to_string()) }.boxed_local().shared()
            })
            .clone()
    });
    let out = fut.await;
    INFLIGHT.with(|m| m.borrow_mut().remove(&key));
    out.map_err(Error::Network)
}

/// What the media cache keeps: its entries, oldest first, with their sizes.
const CACHE_BYTES: u64 = 256 * 1024 * 1024;
const CACHE_ITEM: usize = 16 * 1024 * 1024;

thread_local! {
    static INDEX: RefCell<Option<std::collections::VecDeque<(String, u64)>>> = const { RefCell::new(None) };
}

async fn index(c: &Client) {
    if INDEX.with(|i| i.borrow().is_some()) {
        return;
    }
    let loaded: Vec<(String, u64)> = c.store.meta("media_index").await.ok().flatten().unwrap_or_default();
    INDEX.with(|i| {
        let mut i = i.borrow_mut();
        if i.is_none() {
            *i = Some(loaded.into());
        }
    });
}

/// Media seen before, from this device's store: a reload shows it without the network.
async fn cached(c: &Client, key: &str) -> Option<Fetched> {
    let raw = c.store.media(key).await.ok().flatten()?;
    let n = *raw.first()? as usize;
    let mime = std::str::from_utf8(raw.get(1..1 + n)?).ok().filter(|m| !m.is_empty()).map(str::to_owned);
    Some((Rc::new(raw[1 + n..].to_vec()), mime))
}

/// Keeps fetched media, the oldest going once the cache is full.
fn keep(c: &Client, key: String, bytes: Rc<Vec<u8>>, mime: Option<String>) {
    if bytes.len() > CACHE_ITEM {
        return;
    }
    let c = c.clone();
    js::spawn(async move {
        index(&c).await;
        let m = mime.unwrap_or_default();
        let m = if m.len() > 255 { String::new() } else { m };
        let mut raw = Vec::with_capacity(1 + m.len() + bytes.len());
        raw.push(m.len() as u8);
        raw.extend_from_slice(m.as_bytes());
        raw.extend_from_slice(&bytes);
        let mut batch = crate::store::Batch::default();
        let gone = INDEX.with(|i| {
            let mut i = i.borrow_mut();
            let idx = i.as_mut().expect("loaded above");
            idx.retain(|(k, _)| *k != key);
            idx.push_back((key.clone(), raw.len() as u64));
            let mut total: u64 = idx.iter().map(|(_, s)| s).sum();
            let mut gone = Vec::new();
            while total > CACHE_BYTES && idx.len() > 1 {
                let (k, s) = idx.pop_front().expect("not empty");
                total -= s;
                gone.push(k);
            }
            gone
        });
        for k in gone {
            batch.del_media(&k);
        }
        if batch.media(&c.store, &key, raw).is_err() {
            return;
        }
        let idx: Vec<(String, u64)> = INDEX.with(|i| i.borrow().as_ref().map(|x| x.iter().cloned().collect()).unwrap_or_default());
        if batch.meta(&c.store, "media_index", &idx).is_ok() {
            let _ = c.store.commit(batch, false).await;
        }
    });
}

/// A media reference's bytes (and type): a thumbnail at `size`, or the whole file.
pub async fn load(c: &Client, source: &str, size: Option<(u32, u32, bool)>) -> Result<Fetched> {
    if source.contains("\"local\"") {
        return load_from(c, source, size).await;
    }
    let key = format!("{source}|{size:?}");
    if let Some(hit) = cached(c, &key).await {
        return Ok(hit);
    }
    let got = load_from(c, source, size).await?;
    keep(c, key, got.0.clone(), got.1.clone());
    Ok(got)
}

async fn load_from(c: &Client, source: &str, size: Option<(u32, u32, bool)>) -> Result<Fetched> {
    let src: Value = serde_json::from_str(source).unwrap_or_else(|_| json!({ "url": source }));
    if let Some(local) = src["local"].as_str() {
        return LOCAL.with(|l| l.borrow().get(local).map(|(b, m)| (b.clone(), Some(m.clone())))).ok_or_else(|| Error::invalid("That file has gone"));
    }
    if let Some(file) = src.get("file") {
        let url = file["url"].as_str().ok_or_else(|| Error::invalid("An encrypted file without a URL"))?;
        let (cipher, _) = fetch_shared(c, url, None).await?;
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
        return Ok((Rc::new(out), file["mimetype"].as_str().map(str::to_owned)));
    }
    let url = src["url"].as_str().ok_or_else(|| Error::invalid("No media there"))?;
    fetch_shared(c, url, size).await
}

/// Uploads bytes to the media repository; answers the `mxc://` URI.
pub async fn upload_bytes(c: &Client, data: &[u8], mimetype: &str, filename: Option<&str>, progress: Option<&js_sys::Function>) -> Result<String> {
    let mut path = format!("{}/_matrix/media/v3/upload", c.api.hs);
    if let Some(f) = filename {
        path.push_str(&format!("?filename={}", api::encode(f)));
    }
    let res = match progress {
        Some(p) => {
            let headers = [("authorization", format!("Bearer {}", c.api.token())), ("content-type", mimetype.to_owned())];
            js::upload(&path, &headers, data, p, 600_000).await.map_err(|e| if e == "Cancelled" { Error::Cancelled } else { Error::Network(e) })?
        }
        None => c.api.send("POST", &path, Some(data), Some(mimetype), 600_000).await?,
    };
    if !(200..300).contains(&res.status) {
        return Err(api::server_error(res.status, &res.body, None));
    }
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
    let (cc, txn, local) = (c.clone(), echo.txn.clone(), up.local_id.clone());
    let report = move |done: u64| {
        if let Some(e) = cc.sends.borrow_mut().echoes.iter_mut().find(|e| e.txn == txn) {
            e.progress = Some((done.min(total), total));
        }
        cc.emit(&format!("upload:{local}"), "event", &json!({ "current": done.min(total), "total": total }).to_string());
        let room = cc.sends.borrow().echoes.iter().find(|e| e.txn == txn).map(|e| e.room.clone());
        if let Some(r) = room {
            let mut set = std::collections::BTreeSet::new();
            set.insert(r);
            cc.refresh(&set);
        }
    };
    let report = Rc::new(report);
    let mut content = echo.content.clone();

    let mut thumb_source: Option<Value> = None;
    if let Some((bytes, mime)) = &up.thumbnail {
        let r = report.clone();
        let cb = Closure::<dyn Fn(f64, f64)>::new(move |loaded: f64, _t: f64| r(loaded as u64));
        let f: js_sys::Function = cb.as_ref().unchecked_ref::<js_sys::Function>().clone();
        *up.progress.borrow_mut() = Some(f.clone());
        thumb_source = Some(if encrypted {
            let (cipher, mut info) = encrypt(bytes)?;
            let url = upload_bytes(c, &cipher, "application/octet-stream", None, Some(&f)).await?;
            info["url"] = url.into();
            json!({ "file": info })
        } else {
            json!({ "url": upload_bytes(c, bytes, mime, None, Some(&f)).await? })
        });
        drop(cb);
    }
    if up.cancelled.get() {
        return Err(Error::Cancelled);
    }
    let r = report.clone();
    let cb = Closure::<dyn Fn(f64, f64)>::new(move |loaded: f64, _t: f64| r(thumb_len + loaded as u64));
    let f: js_sys::Function = cb.as_ref().unchecked_ref::<js_sys::Function>().clone();
    *up.progress.borrow_mut() = Some(f.clone());
    let main = if encrypted {
        let (cipher, mut info) = encrypt(&up.data)?;
        let url = upload_bytes(c, &cipher, "application/octet-stream", None, Some(&f)).await?;
        info["url"] = url.into();
        json!({ "file": info })
    } else {
        json!({ "url": upload_bytes(c, &up.data, &up.mimetype, Some(&up.filename), Some(&f)).await? })
    };
    drop(cb);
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
