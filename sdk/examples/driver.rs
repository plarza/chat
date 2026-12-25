//! Drives the native engine through the same interface Swift uses (`chat_engine::ffi`), for the
//! tests: JSON commands on stdin, one per line; answers and what's watched on stdout. Lists are
//! handed over as JavaScript gets them, in hex.
//!
//!   {"id": 1, "fn": "discover", "args": ["http://127.0.0.1:8008"]}
//!   → {"res": 1, "ok": true, "value": "{…}"}
//!   {"id": 2, "fn": "watch", "args": ["rooms"]}
//!   → {"ev": "rooms", "rows": "00…"}

use std::collections::HashMap;
use std::io::{BufRead, Write};
use std::sync::{Arc, Mutex};

use chat_engine::ffi::{self, Engine, EngineError, Watch};
use serde_json::{Value, json};

static OUT: Mutex<()> = Mutex::new(());

fn out(v: Value) {
    let _g = OUT.lock().unwrap();
    let mut o = std::io::stdout().lock();
    let _ = writeln!(o, "{v}");
    let _ = o.flush();
}

fn s(a: &[Value], i: usize) -> String {
    a.get(i).and_then(Value::as_str).unwrap_or_default().to_owned()
}

fn err(e: EngineError) -> Value {
    let EngineError::Failed { message, errcode, status, .. } = e;
    json!({ "message": message, "errcode": errcode, "status": status })
}

fn main() {
    ffi::start();
    let engine: Arc<Mutex<Option<Arc<Engine>>>> = Arc::new(Mutex::new(None));
    let watched: Arc<Mutex<HashMap<String, Arc<Watch>>>> = Arc::default();
    for line in std::io::stdin().lock().lines() {
        let Ok(line) = line else { break };
        let Ok(cmd) = serde_json::from_str::<Value>(&line) else { continue };
        let engine = engine.clone();
        let watched = watched.clone();
        std::thread::spawn(move || {
            let id = cmd["id"].clone();
            let a = cmd["args"].as_array().cloned().unwrap_or_default();
            let current = || engine.lock().unwrap().clone().ok_or_else(|| EngineError::Failed { message: "Not open".into(), errcode: None, status: None, body: None, network: false });
            let r: Result<Value, EngineError> = futures::executor::block_on(async {
                match cmd["fn"].as_str().unwrap_or_default() {
                    "discover" => ffi::discover(s(&a, 0)).await.map(Value::String),
                    "loginPassword" => ffi::login_password(s(&a, 0), s(&a, 1), s(&a, 2)).await.map(|_| Value::Null),
                    "open" => {
                        let key = hex::decode(s(&a, 1)).unwrap_or_default();
                        let sync = a.get(2).and_then(Value::as_bool).unwrap_or(true);
                        let e = Engine::open(s(&a, 0), key, sync).await?;
                        let who = json!({ "userId": e.user_id(), "deviceId": e.device_id() });
                        *engine.lock().unwrap() = Some(e);
                        Ok(who)
                    }
                    "call" => current()?.call(s(&a, 0), a.get(1).map(|v| v.to_string()).unwrap_or_default()).await.map(|v| serde_json::from_str(&v).unwrap_or(Value::Null)),
                    "list" => current()?.list_js(s(&a, 0), a.get(1).map(|v| v.to_string()).unwrap_or_default()).await.map(|b| Value::String(hex::encode(b.bytes()))),
                    "watch" => {
                        let topic = s(&a, 0);
                        let w = current()?.watch(topic.clone()).await?;
                        if let Some(old) = watched.lock().unwrap().insert(topic.clone(), w.clone()) {
                            old.end();
                        }
                        std::thread::spawn(move || {
                            loop {
                                match futures::executor::block_on(w.next_js()) {
                                    Ok(Some(b)) => out(json!({ "ev": topic, "rows": hex::encode(b.bytes()) })),
                                    Ok(None) => return,
                                    Err(e) => return out(json!({ "ev": topic, "error": err(e) })),
                                }
                            }
                        });
                        Ok(Value::Null)
                    }
                    "unwatch" => {
                        if let Some(w) = watched.lock().unwrap().remove(&s(&a, 0)) {
                            w.end();
                        }
                        Ok(Value::Null)
                    }
                    "media" => current()?.media(s(&a, 0), a.get(1).and_then(Value::as_u64).map(|v| v as u32), a.get(2).and_then(Value::as_u64).map(|v| v as u32), false, a.get(3).and_then(Value::as_bool).unwrap_or(false)).await.map(|m| json!({ "bytes": m.data.bytes().len(), "mimetype": m.mimetype })),
                    "sendAttachment" => {
                        let data = hex::decode(s(&a, 1)).unwrap_or_default();
                        current()?.send_attachment(a[0].to_string(), data, a.get(2).and_then(Value::as_str).map(|t| hex::decode(t).unwrap_or_default())).await.map(|_| Value::Null)
                    }
                    "logout" => {
                        let e = engine.lock().unwrap().take();
                        if let Some(e) = e {
                            e.logout(s(&a, 0)).await?;
                        }
                        Ok(Value::Null)
                    }
                    "close" => {
                        let e = engine.lock().unwrap().take();
                        if let Some(e) = e {
                            e.close().await;
                        }
                        Ok(Value::Null)
                    }
                    other => Err(EngineError::Failed { message: format!("No fn {other}"), errcode: None, status: None, body: None, network: false }),
                }
            });
            out(match r {
                Ok(v) => json!({ "res": id, "ok": true, "value": v }),
                Err(e) => json!({ "res": id, "ok": false, "error": err(e) }),
            });
        });
    }
}
