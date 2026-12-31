//! Whole devices of this engine, for the C core's tests to put into the same chats as its own: what one wants asked, as requests to a server, and what it
//! makes of the answers. The server, and who does what when, is the test's.

use std::borrow::Cow;
use std::collections::{BTreeMap, HashMap};
use std::sync::{Arc, LazyLock, Mutex};

use matrix_sdk_crypto::store::types::CrossSigningKeyExport;
use matrix_sdk_crypto::types::requests::{AnyOutgoingRequest, OutgoingRequest as Wanted, OutgoingVerificationRequest, ToDeviceRequest};
use matrix_sdk_crypto::{CollectStrategy, EncryptionSettings, EncryptionSyncChanges, OlmMachine, QrVerificationState, RoomEventDecryptionResult, Verification, VerificationRequest};
use ruma::api::client::keys::{claim_keys, get_keys, upload_keys, upload_signatures};
use ruma::api::client::{message::send_message_event, to_device::send_event_to_device};
use ruma::api::path_builder::VersionHistory;
use ruma::api::{IncomingResponse, IncomingResponseExt, MatrixVersion, OutgoingRequest, OutgoingRequestExt, SupportedVersions, auth_scheme::{AccessToken, SendAccessToken}};
use ruma::events::room::history_visibility::HistoryVisibility;
use ruma::serde::Raw;
use ruma::{OwnedDeviceId, OwnedUserId, RoomId, UserId};
use serde_json::{Value, json};

struct World {
    rt: tokio::runtime::Runtime,
    machines: Vec<OlmMachine>,
}
static WORLDS: LazyLock<Mutex<HashMap<u64, Arc<Mutex<World>>>>> = LazyLock::new(Default::default);

fn http<R>(r: R) -> (String, Value)
where
    R: OutgoingRequest<Authentication = AccessToken, PathBuilder = VersionHistory>,
{
    let versions = SupportedVersions { versions: [MatrixVersion::V1_11].into(), features: Default::default() };
    let h: http::Request<Vec<u8>> = r.try_into_http_request("https://x", SendAccessToken::IfRequired("t"), Cow::Owned(versions)).unwrap();
    (h.uri().path().to_owned(), serde_json::from_slice(h.body()).unwrap_or(Value::Null))
}
fn answered<R: IncomingResponse>(v: &Value) -> R {
    let bytes = serde_json::to_vec(v).unwrap();
    R::try_from_http_response(http::Response::builder().status(200).body(bytes.as_slice()).unwrap()).map_err(|_| "an answer").unwrap()
}
fn to_device(r: &ToDeviceRequest) -> Value {
    json!({ "kind": "to_device", "id": r.txn_id, "path": format!("/_matrix/client/v3/sendToDevice/{}/{}", r.event_type, r.txn_id), "body": { "messages": r.messages } })
}
fn wanted(r: &Wanted) -> Value {
    let id = r.request_id();
    let (kind, (path, body)) = match r.request() {
        AnyOutgoingRequest::KeysUpload(q) => ("upload", http(q.clone())),
        AnyOutgoingRequest::KeysQuery(q) => ("query", ("/_matrix/client/v3/keys/query".to_owned(), json!({ "device_keys": q.device_keys }))),
        AnyOutgoingRequest::KeysClaim(q) => ("claim", http(q.clone())),
        AnyOutgoingRequest::ToDeviceRequest(q) => return to_device(q),
        AnyOutgoingRequest::SignatureUpload(q) => ("signatures", http(q.clone())),
        AnyOutgoingRequest::RoomMessage(_) => return Value::Null,
    };
    json!({ "kind": kind, "id": id, "path": path, "body": body })
}
fn verification(r: OutgoingVerificationRequest) -> Value {
    wanted(&r.into())
}

async fn sent(m: &OlmMachine, kind: &str, id: &str, v: &Value) {
    let id: &ruma::TransactionId = id.into();
    let good = match kind {
        "upload" => m.mark_request_as_sent(id, &answered::<upload_keys::v3::Response>(v)).await,
        "query" => m.mark_request_as_sent(id, &answered::<get_keys::v3::Response>(v)).await,
        "claim" => m.mark_request_as_sent(id, &answered::<claim_keys::v3::Response>(v)).await,
        "to_device" => m.mark_request_as_sent(id, &send_event_to_device::v3::Response::new()).await,
        "signatures" => m.mark_request_as_sent(id, &answered::<upload_signatures::v3::Response>(v)).await,
        _ => m.mark_request_as_sent(id, &send_message_event::v3::Response::new(ruma::EventId::parse("$x").unwrap())).await,
    };
    good.unwrap();
}

fn users(v: &Value) -> Vec<OwnedUserId> {
    v.as_array().into_iter().flatten().filter_map(|u| UserId::parse(u.as_str()?).ok()).collect()
}

/// What this device sees of a verification with another of its owner's.
async fn flow(m: &OlmMachine, a: &Value) -> Value {
    let me = m.user_id().to_owned();
    let id = a["flow"].as_str().unwrap_or_default();
    let mut out: Vec<Value> = vec![];
    let what = a["what"].as_str().unwrap_or_default();
    if what == "ask" {
        use ruma::events::key::verification::VerificationMethod as M;
        let own = m.get_identity(&me, None).await.unwrap().and_then(|i| i.own()).unwrap();
        let (r, q) = own.request_verification_with_methods(vec![M::SasV1, M::QrCodeScanV1, M::QrCodeShowV1, M::ReciprocateV1]).await.unwrap();
        return json!({ "flow": r.flow_id().as_str(), "out": [verification(q)] });
    }
    let find = || -> Option<VerificationRequest> { m.get_verification_request(&me, id) };
    let Some(r) = find() else { return json!({ "step": "none", "out": [] }) };
    let mut qr = Value::Null;
    let mut good = true;
    match what {
        "accept" => {
            use ruma::events::key::verification::VerificationMethod as M;
            out.extend(r.accept_with_methods(vec![M::SasV1, M::QrCodeScanV1, M::QrCodeShowV1, M::ReciprocateV1]).map(verification));
        }
        "code" => {
            if let Ok(Some(q)) = r.generate_qr_code().await {
                qr = json!(q.to_bytes().unwrap());
            }
        }
        "scan" => {
            let bytes: Vec<u8> = a["code"].as_array().unwrap().iter().map(|n| n.as_u64().unwrap() as u8).collect();
            match matrix_sdk_crypto::matrix_sdk_qrcode::QrVerificationData::from_bytes(&bytes) {
                Ok(d) => match r.scan_qr_code(d).await {
                    Ok(Some(q)) => out.extend(q.reciprocate().map(verification)),
                    _ => good = false,
                },
                Err(_) => good = false,
            }
        }
        "scanned" => {
            if let Some(Verification::QrV1(q)) = m.get_verification(&me, id) {
                out.extend(q.confirm_scanning().map(verification));
            }
        }
        "compare" => {
            if let Ok(Some((_, q))) = r.start_sas().await {
                out.push(verification(q));
            }
        }
        "match" => {
            if let Some(Verification::SasV1(s)) = m.get_verification(&me, id) {
                if a["same"] == true {
                    let (all, signed) = s.confirm().await.unwrap();
                    out.extend(all.into_iter().map(verification));
                    out.extend(signed.map(|q| wanted(&q.into())));
                } else {
                    out.extend(s.cancel_with_code(ruma::events::key::verification::cancel::CancelCode::MismatchedSas).map(verification));
                }
            }
        }
        _ => {}
    }
    let mut emoji = Value::Null;
    let step = match m.get_verification(&me, id) {
        Some(Verification::SasV1(s)) => {
            // As the app does: whoever is asked to compare goes along.
            if what == "look" {
                out.extend(s.accept().map(verification));
            }
            emoji = json!(s.emoji().map(|e| e.map(|x| x.description)));
            if s.is_done() { "done" } else if s.is_cancelled() { "cancelled" } else if s.can_be_presented() && !s.have_we_confirmed() { "sas" } else { "waiting" }
        }
        Some(Verification::QrV1(q)) => match q.state() {
            QrVerificationState::Done { .. } => "done",
            QrVerificationState::Cancelled(_) => "cancelled",
            QrVerificationState::Scanned => "scanned",
            QrVerificationState::Started => "ready",
            _ => "waiting",
        },
        _ if r.is_cancelled() => "cancelled",
        _ if r.is_done() => "done",
        _ if r.is_ready() => "ready",
        _ if r.we_started() => "requesting",
        _ => "incoming",
    };
    json!({ "step": step, "emoji": emoji, "code": qr, "good": good, "out": out })
}

async fn run(m: &OlmMachine, a: &Value) -> Value {
    let text = |k: &str| a[k].as_str().unwrap_or_default();
    match a["do"].as_str().unwrap() {
        "out" => json!(m.outgoing_requests().await.unwrap().iter().map(wanted).collect::<Vec<_>>()),
        "sent" => {
            sent(m, text("kind"), text("id"), &a["answer"]).await;
            Value::Null
        }
        "sync" => {
            let mut lists = ruma::api::client::sync::sync_events::DeviceLists::new();
            lists.changed = users(&a["changed"]);
            let counts: BTreeMap<ruma::OneTimeKeyAlgorithm, ruma::UInt> = [("signed_curve25519".into(), a["count"].as_u64().unwrap().try_into().unwrap())].into();
            let events = a["events"].as_array().unwrap().iter().map(|e| Raw::from_json(serde_json::value::to_raw_value(e).unwrap())).collect();
            let fallback: Vec<ruma::OneTimeKeyAlgorithm> = if a["fallback"] == true { vec!["signed_curve25519".into()] } else { vec![] };
            let c = EncryptionSyncChanges { to_device_events: events, changed_devices: &lists, one_time_keys_counts: &counts, unused_fallback_keys: Some(&fallback), next_batch_token: None };
            let (_, keys) = m.receive_sync_changes_msc4186(c, &crate::crypto::settings()).await.unwrap();
            let mut keys: Vec<String> = keys.iter().map(|k| k.session_id.clone()).collect();
            keys.sort();
            json!(keys)
        }
        "track" => {
            m.update_tracked_users(users(&a["users"]).iter().map(|u| u.as_ref())).await.unwrap();
            Value::Null
        }
        "claim" => match m.get_missing_sessions(users(&a["users"]).iter().map(|u| u.as_ref())).await.unwrap() {
            Some((id, q)) => {
                let (path, body) = http(q);
                json!({ "kind": "claim", "id": id, "path": path, "body": body })
            }
            None => Value::Null,
        },
        "share" => {
            let settings = EncryptionSettings { history_visibility: HistoryVisibility::from(text("visibility")), sharing_strategy: CollectStrategy::AllDevices, rotation_period_msgs: a["period"].as_u64().unwrap(), ..Default::default() };
            let all = m.share_room_key(&RoomId::parse(text("room")).unwrap(), users(&a["users"]).iter().map(|u| u.as_ref()), settings).await.unwrap();
            json!(all.iter().map(|r| to_device(r)).collect::<Vec<_>>())
        }
        "seal" => {
            let raw = Raw::from_json(serde_json::value::to_raw_value(&a["content"]).unwrap());
            let out = m.encrypt_room_event_raw(&RoomId::parse(text("room")).unwrap(), text("type"), &raw).await.unwrap();
            serde_json::from_str(out.content.json().get()).unwrap()
        }
        "open" => {
            let raw = Raw::from_json(serde_json::value::to_raw_value(&a["event"]).unwrap());
            match m.try_decrypt_room_event(&raw, &RoomId::parse(text("room")).unwrap(), &crate::crypto::settings()).await.unwrap() {
                RoomEventDecryptionResult::Decrypted(d) => {
                    json!({ "clear": serde_json::from_str::<Value>(d.event.json().get()).unwrap(), "shield": crate::crypto::shield(&d.encryption_info.verification_state).map(|s| s.1) })
                }
                RoomEventDecryptionResult::UnableToDecrypt(i) => json!({ "cause": crate::crypto::utd_cause(&i.reason) }),
            }
        }
        "identity" => {
            let q = m.bootstrap_cross_signing(a["reset"] == true).await.unwrap();
            let keys = json!({ "master_key": q.upload_signing_keys_req.master_key, "self_signing_key": q.upload_signing_keys_req.self_signing_key, "user_signing_key": q.upload_signing_keys_req.user_signing_key });
            let mut after: Vec<Value> = q.upload_keys_req.iter().map(wanted).collect();
            after.push(wanted(&q.upload_signatures_req.into()));
            json!({ "keys": keys, "out": after })
        }
        "export" => {
            let e = m.export_cross_signing_keys().await.unwrap();
            json!(e.map(|e| json!([e.master_key, e.self_signing_key, e.user_signing_key])))
        }
        "import" => {
            let k = |i: usize| a["seeds"][i].as_str().map(str::to_owned);
            let good = m.import_cross_signing_keys(CrossSigningKeyExport { master_key: k(0), self_signing_key: k(1), user_signing_key: k(2) }).await.is_ok();
            let me = m.get_device(m.user_id(), m.device_id(), None).await.unwrap().unwrap();
            json!({ "good": good, "out": me.verify().await.ok().map(|q| wanted(&q.into())) })
        }
        "sign_user" => {
            let them = m.get_identity(&UserId::parse(text("user")).unwrap(), None).await.unwrap().and_then(|i| i.other());
            match them {
                Some(i) => json!(i.verify().await.ok().map(|q| wanted(&q.into()))),
                None => Value::Null,
            }
        }
        "about" => {
            let user = UserId::parse(text("user")).unwrap();
            let i = m.get_identity(&user, None).await.unwrap();
            let mut devices: Vec<Value> = m.get_user_devices(&user, None).await.unwrap().devices().map(|d| json!([d.device_id(), d.is_verified(), d.is_cross_signed_by_owner()])).collect();
            devices.sort_by_key(|d| d[0].as_str().unwrap().to_owned());
            json!({ "identity": i.map(|i| json!([i.is_verified(), i.was_previously_verified()])), "devices": devices })
        }
        "flow" => flow(m, a).await,
        _ => unreachable!(),
    }
}

pub fn answer(a: &Value) -> Option<Value> {
    let world = a["world"].as_u64()?;
    if a["do"] == "end" {
        WORLDS.lock().unwrap().remove(&world);
        return Some(Value::Null);
    }
    let w = WORLDS
        .lock()
        .unwrap()
        .entry(world)
        .or_insert_with(|| Arc::new(Mutex::new(World { rt: tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap(), machines: vec![] })))
        .clone();
    let mut w = w.lock().unwrap();
    if a["do"] == "new" {
        let device: OwnedDeviceId = a["device"].as_str()?.into();
        let m = w.rt.block_on(OlmMachine::new(&UserId::parse(a["user"].as_str()?).ok()?, &device));
        w.machines.push(m);
        return Some(json!(w.machines.len() - 1));
    }
    let m = w.machines[a["n"].as_u64()? as usize].clone();
    Some(w.rt.block_on(run(&m, a)))
}
