//! Drives the native engine through the same interface Swift uses (`chat_sdk::ffi`), for the
//! tests: JSON commands on stdin, one per line; answers and everything emitted on stdout.
//!
//!   {"id": 1, "fn": "discover", "args": ["http://127.0.0.1:8008"]}
//!   → {"res": 1, "ok": true, "value": "{…}"}
//!   → {"ev": "rooms", "kind": "snapshot", "data": {…}}

use std::io::{BufRead, Write};
use std::sync::{Arc, Mutex};

use chat_sdk::ffi::{self, Engine, EngineError, Listener};
use serde_json::{Value, json};

static OUT: Mutex<()> = Mutex::new(());

fn out(v: Value) {
    let _g = OUT.lock().unwrap();
    let mut o = std::io::stdout().lock();
    let _ = writeln!(o, "{v}");
    let _ = o.flush();
}

struct Print;
impl Listener for Print {
    fn emit(&self, topic: String, kind: String, payload: String) {
        let data: Value = serde_json::from_str(&payload).unwrap_or(Value::String(payload));
        out(json!({ "ev": topic, "kind": kind, "data": data }));
    }
}

fn s(a: &[Value], i: usize) -> String {
    a.get(i).and_then(Value::as_str).unwrap_or_default().to_owned()
}

fn err(e: EngineError) -> Value {
    let EngineError::Failed { message, errcode, status, .. } = e;
    json!({ "message": message, "errcode": errcode, "status": status })
}

fn main() {
    let engine: Arc<Mutex<Option<Arc<Engine>>>> = Arc::new(Mutex::new(None));
    for line in std::io::stdin().lock().lines() {
        let Ok(line) = line else { break };
        let Ok(cmd) = serde_json::from_str::<Value>(&line) else { continue };
        let engine = engine.clone();
        std::thread::spawn(move || {
            let id = cmd["id"].clone();
            let a = cmd["args"].as_array().cloned().unwrap_or_default();
            let current = || engine.lock().unwrap().clone().ok_or_else(|| EngineError::Failed { message: "Not open".into(), errcode: None, status: None, body: None, network: false });
            let r: Result<Value, EngineError> = futures::executor::block_on(async {
                match cmd["fn"].as_str().unwrap_or_default() {
                    "discover" => ffi::discover(s(&a, 0)).await.map(Value::String),
                    "loginPassword" => ffi::login_password(s(&a, 0), s(&a, 1), s(&a, 2)).await.map(|_| Value::Null),
                    "adoptSession" => ffi::adopt_session(s(&a, 0)).await.map(|_| Value::Null),
                    "open" => {
                        let key = hex::decode(s(&a, 1)).unwrap_or_default();
                        let pass = a.get(2).and_then(Value::as_str).map(str::to_owned);
                        let sync = a.get(3).and_then(Value::as_bool).unwrap_or(true);
                        let e = Engine::open(s(&a, 0), key, pass, sync, Arc::new(Print)).await?;
                        let who = json!({ "userId": e.user_id(), "deviceId": e.device_id() });
                        *engine.lock().unwrap() = Some(e);
                        Ok(who)
                    }
                    "call" => current()?.call(s(&a, 0), a.get(1).map(|v| v.to_string()).unwrap_or_default()).await.map(|v| serde_json::from_str(&v).unwrap_or(Value::Null)),
                    "subscribe" => current()?.subscribe(s(&a, 0)).await.map(|_| Value::Null),
                    "unsubscribe" => {
                        current()?.unsubscribe(s(&a, 0));
                        Ok(Value::Null)
                    }
                    "media" => current()?.media(s(&a, 0), a.get(1).and_then(Value::as_u64).map(|v| v as u32), a.get(2).and_then(Value::as_u64).map(|v| v as u32), false).await.map(|m| json!({ "bytes": m.data.len(), "mimetype": m.mimetype })),
                    "sendAttachment" => {
                        let data = hex::decode(s(&a, 1)).unwrap_or_default();
                        current()?.send_attachment(a[0].to_string(), data, None).await.map(|_| Value::Null)
                    }
                    "close" => {
                        if let Some(e) = engine.lock().unwrap().take() {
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
