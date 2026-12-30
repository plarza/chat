//! Drives the native engine through the same functions C calls (`chat_engine::capi`), for the tests: JSON commands on stdin, one per
//! line; answers and what's watched on stdout. Lists are handed over as JavaScript gets them, in hex.
//!
//!   {"id": 1, "fn": "discover", "args": ["http://127.0.0.1:8008"]}
//!   → {"res": 1, "ok": true, "value": "{…}"}
//!   {"id": 2, "fn": "watch", "args": ["rooms"]}
//!   → {"ev": "rooms", "rows": "00…"}

use std::collections::BTreeMap;
use std::ffi::{CStr, CString, c_char, c_void};
use std::io::{BufRead, Write};
use std::sync::mpsc::{Sender, channel};
use std::sync::{Arc, Mutex};

use chat_engine::capi::*;
use serde_json::{Value, json};

fn out(v: Value) {
    let mut o = std::io::stdout().lock();
    let _ = writeln!(o, "{v}");
    let _ = o.flush();
}

fn s(a: &[Value], i: usize) -> CString {
    CString::new(a.get(i).and_then(Value::as_str).unwrap_or_default()).unwrap_or_default()
}

fn arg(a: &[Value], i: usize) -> CString {
    CString::new(a.get(i).map(Value::to_string).unwrap_or_default()).unwrap_or_default()
}

/// C's text: null for none.
unsafe fn text(s: *const c_char) -> Value {
    if s.is_null() { Value::Null } else { unsafe { CStr::from_ptr(s) }.to_string_lossy().into() }
}

unsafe fn failed(p: *const ChatProblem) -> Option<Value> {
    unsafe { p.as_ref().map(|p| json!({ "message": text(p.message), "errcode": text(p.code), "status": (p.status != 0).then_some(p.status) })) }
}

unsafe fn taken(b: *mut ChatBytes) -> Option<Vec<u8>> {
    if b.is_null() {
        return None;
    }
    unsafe {
        let bytes = std::slice::from_raw_parts(chat_bytes_at(b).cast::<u8>(), chat_bytes_length(b)).to_vec();
        chat_bytes_drop(b);
        Some(bytes)
    }
}

type Told<T> = Result<T, Value>;

unsafe fn tell<T>(of: *mut c_void, told: Told<T>) {
    let _ = unsafe { Box::from_raw(of.cast::<Sender<Told<T>>>()) }.send(told);
}

unsafe extern "C" fn done(of: *mut c_void, p: *const ChatProblem, b: *mut ChatBytes) {
    unsafe { tell(of, failed(p).map_or_else(|| Ok(taken(b)), Err)) }
}

unsafe extern "C" fn opened(of: *mut c_void, p: *const ChatProblem, e: *mut ChatEngine) {
    unsafe { tell(of, failed(p).map_or_else(|| Ok(e as usize), Err)) }
}

unsafe extern "C" fn fetched(of: *mut c_void, p: *const ChatProblem, b: *mut ChatBytes, kind: *const c_char) {
    unsafe { tell(of, failed(p).map_or_else(|| Ok(json!({ "bytes": taken(b).map_or(0, |b| b.len()), "mimetype": text(kind) })), Err)) }
}

/// Asks, and waits for the answer.
fn wait<T>(ask: impl FnOnce(*mut c_void)) -> Told<T> {
    let (tx, rx) = channel::<Told<T>>();
    ask(Box::into_raw(Box::new(tx)).cast());
    rx.recv().unwrap_or_else(|_| Err(problem("Never answered")))
}

fn problem(message: &str) -> Value {
    json!({ "message": message, "errcode": null, "status": null })
}

fn answer(b: Option<Vec<u8>>) -> Value {
    b.map_or(Value::Null, |b| serde_json::from_slice(&b).unwrap_or(Value::Null))
}

unsafe extern "C" fn free(of: *mut c_void) {
    drop(unsafe { Box::from_raw(of.cast::<Vec<u8>>()) });
}

fn given(bytes: Option<Vec<u8>>) -> ChatGiven {
    let Some(bytes) = bytes else { return ChatGiven { at: std::ptr::null(), length: 0, free: None, of: std::ptr::null_mut() } };
    let bytes = Box::new(bytes);
    let (at, length) = (bytes.as_ptr().cast(), bytes.len());
    ChatGiven { at, length, free: Some(free), of: Box::into_raw(bytes).cast() }
}

/// The engine, and what it watches: addresses, for they go from thread to thread. Whoever closes it waits for those who call it.
type Shared = Arc<std::sync::RwLock<usize>>;

/// The watches there are: one is asked for its next, and let go of, while this is held.
static WATCHED: Mutex<BTreeMap<String, usize>> = Mutex::new(BTreeMap::new());

fn main() {
    chat_start();
    let engine: Shared = Arc::default();
    for line in std::io::stdin().lock().lines() {
        let Ok(line) = line else { break };
        let Ok(cmd) = serde_json::from_str::<Value>(&line) else { continue };
        let engine = engine.clone();
        std::thread::spawn(move || {
            let id = cmd["id"].clone();
            let a = cmd["args"].as_array().cloned().unwrap_or_default();
            // SAFETY: the functions are called as the header says.
            let r = unsafe { run(cmd["fn"].as_str().unwrap_or_default(), &a, &engine) };
            out(match r {
                Ok(v) => json!({ "res": id, "ok": true, "value": v }),
                Err(e) => json!({ "res": id, "ok": false, "error": e }),
            });
        });
    }
}

unsafe fn run(name: &str, a: &[Value], engine: &Shared) -> Told<Value> {
    // Begins a call while nobody closes the engine; it's waited for without the lock.
    let with = |ask: &dyn Fn(*mut ChatEngine)| {
        let e = engine.read().unwrap();
        if *e == 0 { Err(problem("Not open")) } else { Ok(ask(*e as *mut ChatEngine)) }
    };
    let call = |ask: &dyn Fn(*mut ChatEngine, *mut c_void)| -> Told<Option<Vec<u8>>> {
        let (tx, rx) = channel::<Told<Option<Vec<u8>>>>();
        with(&|e| ask(e, Box::into_raw(Box::new(tx.clone())).cast()))?;
        rx.recv().unwrap_or_else(|_| Err(problem("Never answered")))
    };
    unsafe {
        match name {
            "discover" => wait(|of| { chat_discover(s(a, 0).as_ptr(), Some(done), of); }).map(|b: Option<Vec<u8>>| Value::String(String::from_utf8(b.unwrap_or_default()).unwrap_or_default())),
            "loginPassword" => wait::<Option<Vec<u8>>>(|of| { chat_password_on(s(a, 0).as_ptr(), s(a, 1).as_ptr(), s(a, 2).as_ptr(), s(a, 3).as_ptr(), Some(done), of); }).map(answer),
            "startOAuth" => wait(|of| { chat_oauth_start_on(s(a, 0).as_ptr(), s(a, 1).as_ptr(), s(a, 2).as_ptr(), s(a, 3).as_ptr(), Some(done), of); }).map(|b: Option<Vec<u8>>| Value::String(String::from_utf8(b.unwrap_or_default()).unwrap_or_default())),
            "finishOAuth" => wait::<Option<Vec<u8>>>(|of| { chat_oauth_finish(s(a, 0).as_ptr(), Some(done), of); }).map(answer),
            "open" => {
                let key = hex::decode(a.get(1).and_then(Value::as_str).unwrap_or_default()).unwrap_or_default();
                if key.len() != 32 {
                    return Err(problem("The store key must be 32 bytes"));
                }
                let e = wait::<usize>(|of| chat_open(s(a, 0).as_ptr(), key.as_ptr(), a.get(2).and_then(Value::as_bool).unwrap_or(true), Some(opened), of))?;
                *engine.write().unwrap() = e;
                let e = e as *const ChatEngine;
                Ok(json!({ "userId": text(chat_user(e)), "deviceId": text(chat_device(e)) }))
            }
            "call" => call(&|e, of| { chat_call(e, s(a, 0).as_ptr(), arg(a, 1).as_ptr(), Some(done), of); }).map(answer),
            "list" => call(&|e, of| { list_as(e, s(a, 0).as_ptr(), arg(a, 1).as_ptr(), true, Some(done), of); }).map(|b| Value::String(hex::encode(b.unwrap_or_default()))),
            "watch" => {
                let name = a.first().and_then(Value::as_str).unwrap_or_default().to_owned();
                let w = Mutex::new(0);
                with(&|e| *w.lock().unwrap() = chat_watch(e, s(a, 0).as_ptr()) as usize)?;
                let w = w.into_inner().unwrap();
                let mut watched = WATCHED.lock().unwrap();
                if let Some(old) = watched.insert(name.clone(), w) {
                    chat_watch_end(old as *mut ChatWatch);
                }
                follow(name, w);
                Ok(Value::Null)
            }
            "unwatch" => {
                let mut watched = WATCHED.lock().unwrap();
                if let Some(w) = watched.remove(a.first().and_then(Value::as_str).unwrap_or_default()) {
                    chat_watch_end(w as *mut ChatWatch);
                }
                Ok(Value::Null)
            }
            "media" => {
                let (tx, rx) = channel::<Told<Value>>();
                let side = a.get(1).and_then(Value::as_u64).unwrap_or(0) as u32;
                with(&|e| { chat_media(e, s(a, 0).as_ptr(), side, false, a.get(3).and_then(Value::as_bool).unwrap_or(false), Some(fetched), Box::into_raw(Box::new(tx.clone())).cast()); })?;
                rx.recv().unwrap_or_else(|_| Err(problem("Never answered")))
            }
            "sendAttachment" => {
                let bytes = |i: usize| a.get(i).and_then(Value::as_str).map(|t| hex::decode(t).unwrap_or_default());
                call(&|e, of| { chat_send_file(e, arg(a, 0).as_ptr(), given(Some(bytes(1).unwrap_or_default())), given(bytes(2)), Some(done), of); }).map(|_| Value::Null)
            }
            "logout" | "close" => {
                let e = std::mem::take(&mut *engine.write().unwrap()) as *mut ChatEngine;
                if !e.is_null() {
                    wait::<Option<Vec<u8>>>(|of| if name == "close" { chat_close(e, Some(done), of) } else { chat_logout(e, s(a, 0).as_ptr(), Some(done), of) })?;
                }
                Ok(Value::Null)
            }
            other => Err(problem(&format!("No fn {other}"))),
        }
    }
}

/// With `WATCHED` held: asks a watch for its next update, and again from each answer, on the engine's thread. One that was let go of answers that it has
/// ended, and isn't asked again.
fn follow(topic: String, w: usize) {
    unsafe extern "C" fn next(of: *mut c_void, p: *const ChatProblem, b: *mut ChatBytes) {
        let (topic, w) = *unsafe { Box::from_raw(of.cast::<(String, usize)>()) };
        match unsafe { (failed(p), taken(b)) } {
            (Some(e), _) => out(json!({ "ev": topic, "error": e })),
            (None, Some(rows)) => {
                out(json!({ "ev": topic, "rows": hex::encode(rows) }));
                let watched = WATCHED.lock().unwrap();
                if watched.get(&topic) == Some(&w) {
                    follow(topic, w);
                }
            }
            (None, None) => {}
        }
    }
    unsafe { next_as(w as *mut ChatWatch, true, Some(next), Box::into_raw(Box::new((topic, w))).cast()) }
}
