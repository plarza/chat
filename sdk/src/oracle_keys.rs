//! The ratchets of this engine, asked for by the C core's tests: each `world` holds a few accounts and sessions, by number, for as long as its test goes on.

use std::collections::HashMap;
use std::sync::{Arc, LazyLock, Mutex};

use matrix_sdk_crypto::vodozemac::{
    Curve25519PublicKey, Curve25519SecretKey, base64_decode, base64_encode,
    megolm::{ExportedSessionKey, GroupSession, InboundGroupSession, MegolmMessage, SessionConfig as GroupConfig, SessionKey, SessionOrdering},
    olm::{Account, OlmMessage, Session, SessionConfig},
    pk_encryption::{Message, PkDecryption, PkEncryption},
};
use serde_json::{Value, json};

#[derive(Default)]
struct World {
    accounts: Vec<Account>,
    sessions: Vec<Session>,
    out: Vec<GroupSession>,
    group: Vec<InboundGroupSession>,
}
static WORLDS: LazyLock<Mutex<HashMap<u64, Arc<Mutex<World>>>>> = LazyLock::new(Default::default);

fn key(v: &Value) -> Option<Curve25519PublicKey> {
    Curve25519PublicKey::from_base64(v.as_str()?).ok()
}

pub fn answer(a: &Value) -> Option<Value> {
    let world = a["world"].as_u64()?;
    if a["do"] == "end" {
        WORLDS.lock().unwrap().remove(&world);
        return Some(Value::Null);
    }
    let w = WORLDS.lock().unwrap().entry(world).or_default().clone();
    let mut w = w.lock().unwrap();
    let n = a["n"].as_u64().unwrap_or(0) as usize;
    let text = |k: &str| a[k].as_str().unwrap_or_default();
    Some(match a["do"].as_str()? {
        "account" => {
            let mut x = Account::new();
            x.generate_one_time_keys(4);
            x.generate_fallback_key();
            let mut keys: Vec<String> = x.one_time_keys().values().map(|k| k.to_base64()).collect();
            keys.extend(x.fallback_key().values().map(|k| k.to_base64()));
            w.accounts.push(x);
            json!({ "n": w.accounts.len() - 1, "curve": w.accounts.last()?.curve25519_key().to_base64(), "ed": w.accounts.last()?.ed25519_key().to_base64(), "keys": keys, "pickle": w.accounts.last()?.pickle() })
        }
        "sign" => json!(w.accounts[n].sign(text("text")).to_base64()),
        "begin" => {
            let s = w.accounts[n].create_outbound_session(SessionConfig::version_1(), key(&a["identity"])?, key(&a["one_time"])?).ok();
            json!(s.map(|s| {
                let id = s.session_id();
                w.sessions.push(s);
                json!([w.sessions.len() - 1, id])
            }))
        }
        "accept" => match OlmMessage::from_parts(0, &base64_decode(text("message")).unwrap_or_default()) {
            Ok(OlmMessage::PreKey(m)) => match w.accounts[n].create_inbound_session(SessionConfig::version_1(), key(&a["identity"])?, &m) {
                Ok(r) => {
                    let id = r.session.session_id();
                    w.sessions.push(r.session);
                    json!([w.sessions.len() - 1, id, String::from_utf8_lossy(&r.plaintext)])
                }
                Err(_) => Value::Null,
            },
            _ => Value::Null,
        },
        "seal" => {
            let (kind, bytes) = w.sessions[n].encrypt(text("text")).ok()?.to_parts();
            json!([kind, base64_encode(bytes)])
        }
        "open" => match OlmMessage::from_parts(a["kind"].as_u64()? as usize, &base64_decode(text("message")).unwrap_or_default()) {
            Ok(m) => json!(w.sessions[n].decrypt(&m).ok().map(|p| String::from_utf8_lossy(&p).into_owned())),
            Err(_) => Value::Null,
        },
        "pickle" => json!(w.sessions[n].pickle()),
        "group" => {
            let g = GroupSession::new(GroupConfig::version_1());
            w.out.push(g);
            json!([w.out.len() - 1, w.out.last()?.session_id(), w.out.last()?.session_key().to_base64()])
        }
        "group_key" => json!(w.out[n].session_key().to_base64()),
        "group_seal" => json!(w.out[n].encrypt(text("text")).to_base64()),
        "group_in" => {
            let s = if a["exported"] == true {
                ExportedSessionKey::from_base64(text("key")).ok().map(|k| InboundGroupSession::import(&k, GroupConfig::version_1()))
            } else {
                SessionKey::from_base64(text("key")).ok().map(|k| InboundGroupSession::new(&k, GroupConfig::version_1()))
            };
            json!(s.map(|s| {
                w.group.push(s);
                w.group.len() - 1
            }))
        }
        "group_open" => match MegolmMessage::from_base64(text("message")) {
            Ok(m) => json!(w.group[n].decrypt(&m).ok().map(|d| json!([String::from_utf8_lossy(&d.plaintext), d.message_index]))),
            Err(_) => Value::Null,
        },
        "group_export" => json!(w.group[n].export_at(a["at"].as_u64()? as u32).map(|k| k.to_base64())),
        "group_pickle" => json!(w.group[n].pickle()),
        "group_compare" => {
            let (x, y) = (n, a["with"].as_u64()? as usize);
            if x == y {
                return Some(json!(1));
            }
            let mut other = InboundGroupSession::from_pickle(w.group[y].pickle());
            json!(match w.group[x].compare(&mut other) {
                SessionOrdering::Better => 0,
                SessionOrdering::Equal => 1,
                SessionOrdering::Worse => 2,
                SessionOrdering::Unconnected => 3,
            })
        }
        "box_seal" => {
            let m = PkEncryption::from_key(key(&a["key"])?).encrypt(text("text").as_bytes()).ok()?;
            json!([m.ephemeral_key.to_base64(), base64_encode(m.mac), base64_encode(m.ciphertext)])
        }
        "box_open" => {
            let secret: [u8; 32] = base64_decode(text("secret")).ok()?.try_into().ok()?;
            let m = Message::from_base64(text("sealed"), text("mac"), text("ephemeral")).ok();
            json!(m.and_then(|m| PkDecryption::from_key(Curve25519SecretKey::from_slice(&secret)).decrypt(&m).ok()).map(|p| String::from_utf8_lossy(&p).into_owned()))
        }
        _ => return None,
    })
}
