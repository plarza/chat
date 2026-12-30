//! Verifying devices and people, with emoji (SAS) or a QR code, as one flow at a time:
//! `VerificationFlow` in protocol.ts.

use matrix_sdk_crypto::{Sas, SasState, Verification, VerificationRequest, VerificationRequestState, QrVerification, QrVerificationState};
use serde_json::{Value, json};

use crate::client::Client;
use crate::error::{Error, Result};
use crate::{crypto, rt};

/// The flow the UI follows: (other user, flow id).
#[derive(Clone, Debug, Default)]
pub struct Current {
    pub user: Option<String>,
    pub flow: Option<String>,
}

fn emit(c: &Client, v: Value) {
    c.feeds.set("verification", v.to_string());
}

fn request(c: &Client) -> Option<VerificationRequest> {
    let cur = c.verification.borrow().clone();
    let user = ruma::UserId::parse(cur.user.as_deref()?).ok()?;
    c.olm.get_verification_request(&user, cur.flow.as_deref()?)
}

fn verification(c: &Client) -> Option<Verification> {
    let cur = c.verification.borrow().clone();
    let user = ruma::UserId::parse(cur.user.as_deref()?).ok()?;
    c.olm.get_verification(&user, cur.flow.as_deref()?)
}

/// None is going on: there is none, or what is shown of the last one is only how it ended, and gives way to a new request.
fn free(c: &Client) -> bool {
    c.verification.borrow().flow.is_none()
        || match verification(c) {
            Some(Verification::SasV1(s)) => s.is_done() || s.is_cancelled(),
            Some(Verification::QrV1(q)) if q.is_done() || q.is_cancelled() => true,
            _ => request(c).is_none_or(|r| r.is_done() || r.is_cancelled()),
        }
}

/// After each sync: a new request someone sent, or a change in the one going on.
pub fn poll(c: &Client) {
    if free(c) {
        // A request from another device of ours, or another person.
        let Ok(me) = ruma::UserId::parse(c.me.as_str()) else { return };
        if let Some(r) = c.olm.get_verification_requests(&me).into_iter().find(|r| !r.we_started() && !r.is_ready() && !r.is_cancelled() && !r.is_done()) {
            *c.verification.borrow_mut() = Current { user: Some(r.other_user().to_string()), flow: Some(r.flow_id().as_str().to_owned()) };
            *c.qr.borrow_mut() = None;
            watch(c, r);
        }
        return;
    }
    show(c);
}

pub fn to_device(c: &Client, ev: &Value) {
    // A request from someone other than us arrives as a to-device message too.
    if ev["type"] == "m.key.verification.request"
        && free(c)
        && let (Some(sender), Some(tx)) = (ev["sender"].as_str(), ev["content"]["transaction_id"].as_str())
        && let Ok(user) = ruma::UserId::parse(sender)
        && let Some(r) = c.olm.get_verification_request(&user, tx)
    {
        *c.verification.borrow_mut() = Current { user: Some(sender.to_owned()), flow: Some(tx.to_owned()) };
        *c.qr.borrow_mut() = None;
        watch(c, r);
    }
}

fn watch(c: &Client, r: VerificationRequest) {
    show(c);
    let c = c.clone();
    c.runtime.clone().spawn(async move {
        use futures_util::StreamExt;
        let mut changes = r.changes();
        while let Some(s) = changes.next().await {
            // The other side started comparing emoji: this one goes along, as nobody is asked to.
            if let VerificationRequestState::Transitioned { verification: Verification::SasV1(sas), .. } = s
                && let Some(out) = sas.accept()
            {
                watch_sas(&c, *sas);
                if let Err(e) = crypto::send_request(&c, &out.into()).await {
                    aza_rt::warn!("couldn't accept a verification", why = aza_rt::kind(&e), status = e.status());
                }
            }
            show(&c);
            crypto::pump(&c);
            if r.is_done() || r.is_cancelled() {
                break;
            }
        }
    });
}

fn watch_sas(c: &Client, sas: Sas) {
    let c = c.clone();
    c.runtime.clone().spawn(async move {
        use futures_util::StreamExt;
        let mut changes = sas.changes();
        while let Some(s) = changes.next().await {
            show(&c);
            crypto::pump(&c);
            if matches!(s, SasState::Done { .. } | SasState::Cancelled(_)) {
                break;
            }
        }
    });
}

fn watch_qr(c: &Client, qr: QrVerification) {
    let c = c.clone();
    c.runtime.clone().spawn(async move {
        use futures_util::StreamExt;
        let mut changes = qr.changes();
        while let Some(s) = changes.next().await {
            show(&c);
            crypto::pump(&c);
            if matches!(s, QrVerificationState::Done { .. } | QrVerificationState::Cancelled(_)) {
                break;
            }
        }
    });
}

/// Shows the flow's state.
pub fn show(c: &Client) {
    if c.verification.borrow().flow.is_none() {
        return emit(c, json!({ "step": "idle" }));
    }
    match verification(c) {
        Some(Verification::SasV1(sas)) => {
            if sas.is_done() {
                return emit(c, json!({ "step": "done" }));
            }
            if sas.is_cancelled() {
                return emit(c, json!({ "step": "cancelled", "reason": sas.cancel_info().map(|i| i.reason().to_owned()) }));
            }
            if sas.can_be_presented() {
                let emojis: Option<Vec<Value>> = sas.emoji().map(|e| e.iter().map(|x| json!({ "symbol": x.symbol, "description": x.description })).collect());
                let decimals = sas.decimals().map(|(a, b, c)| vec![a, b, c]);
                if sas.have_we_confirmed() {
                    return emit(c, json!({ "step": "waiting" }));
                }
                return emit(c, json!({ "step": "sas", "emojis": emojis, "decimals": decimals }));
            }
            return emit(c, json!({ "step": "waiting" }));
        }
        // Ours is made and shown, and nobody has scanned it: still ready for either way.
        Some(Verification::QrV1(qr)) if !matches!(qr.state(), QrVerificationState::Started) => {
            if qr.is_done() {
                return emit(c, json!({ "step": "done" }));
            }
            if qr.is_cancelled() {
                return emit(c, json!({ "step": "cancelled", "reason": qr.cancel_info().map(|i| i.reason().to_owned()) }));
            }
            if qr.has_been_scanned() && !qr.has_been_confirmed() {
                return emit(c, json!({ "step": "qrScanned" }));
            }
            return emit(c, json!({ "step": "waiting" }));
        }
        _ => {}
    }
    let Some(r) = request(c) else { return emit(c, json!({ "step": "idle" })) };
    let v = match r.state() {
        VerificationRequestState::Created { .. } | VerificationRequestState::Requested { .. } if r.we_started() => {
            json!({ "step": "requesting", "userId": r.other_user().to_string() })
        }
        VerificationRequestState::Requested { other_device_data, .. } => json!({
            "step": "incoming",
            "request": {
                "flowId": r.flow_id().as_str(),
                "senderId": r.other_user().to_string(),
                "deviceId": other_device_data.device_id().to_string(),
                "deviceName": other_device_data.display_name(),
            }
        }),
        // To the crate the request has gone on as soon as our code is made, though nobody has read it: either way is still open.
        s if matches!(&s, VerificationRequestState::Ready { .. })
            || matches!(&s, VerificationRequestState::Transitioned { verification: Verification::QrV1(qr), .. } if matches!(qr.state(), QrVerificationState::Started)) =>
        {
            let qr = c.qr.borrow().clone();
            match qr {
                Some(bytes) => json!({ "step": "ready", "qr": bytes }),
                None => json!({ "step": "ready" }),
            }
        }
        VerificationRequestState::Transitioned { .. } => json!({ "step": "waiting" }),
        VerificationRequestState::Done => json!({ "step": "done" }),
        VerificationRequestState::Cancelled(info) => json!({ "step": "cancelled", "reason": info.reason() }),
        _ => json!({ "step": "waiting" }),
    };
    emit(c, v);
}

/// Asks another of your devices (no user), or someone, to verify.
pub async fn request_verification(c: &Client, user: Option<String>) -> Result<()> {
    let me = ruma::UserId::parse(c.me.as_str()).map_err(|_| Error::invalid("Bad user id"))?;
    let target = user.unwrap_or_else(|| c.me.clone());
    let uid = ruma::UserId::parse(target.as_str()).map_err(|_| Error::invalid("Bad user id"))?;
    crypto::send_outgoing(c).await.ok();
    use ruma::events::key::verification::VerificationMethod as M;
    let methods = vec![M::SasV1, M::QrCodeScanV1, M::QrCodeShowV1, M::ReciprocateV1];
    let (req, out) = if uid == me {
        let own = c.olm.get_identity(&me, None).await?.and_then(|i| i.own()).ok_or_else(|| Error::invalid("Set up this account's identity first"))?;
        own.request_verification_with_methods(methods).await?
    } else {
        let other = c.olm.get_identity(&uid, None).await?.and_then(|i| i.other()).ok_or_else(|| Error::invalid("They can't be verified yet"))?;
        let dm = c.derived().direct.iter().find(|(_, u)| **u == target).map(|(r, _)| r.clone()).ok_or_else(|| Error::invalid("Start a chat with them first"))?;
        let rid = ruma::RoomId::parse(dm.as_str()).map_err(|_| Error::invalid("Bad room"))?;
        let content = other.verification_request_content(Some(methods));
        let txn = crate::timeline::send::new_txn();
        let v = c.api.put(&format!("/_matrix/client/v3/rooms/{}/send/m.room.message/{}", crate::api::encode(&dm), txn), &serde_json::to_value(&content)?).await?;
        let eid = v["event_id"].as_str().and_then(|e| ruma::EventId::parse(e).ok()).ok_or_else(|| Error::invalid("No event id"))?;
        let req = other.request_verification(&rid, &eid, None);
        *c.verification.borrow_mut() = Current { user: Some(target.clone()), flow: Some(eid.to_string()) };
        *c.qr.borrow_mut() = None;
        watch(c, req);
        return Ok(());
    };
    crypto::send_request(c, &out.into()).await.ok();
    *c.verification.borrow_mut() = Current { user: Some(target), flow: Some(req.flow_id().as_str().to_owned()) };
    *c.qr.borrow_mut() = None;
    watch(c, req);
    Ok(())
}

pub async fn accept(c: &Client) -> Result<()> {
    let r = request(c).ok_or_else(|| Error::invalid("Nothing to accept"))?;
    if let Some(out) = r.accept() {
        crypto::send_request(c, &out.into()).await?;
    }
    after_ready(c).await;
    Ok(())
}

/// Both sides ready: make the QR code to show, if the other can scan.
async fn after_ready(c: &Client) {
    for _ in 0..50 {
        if let Some(r) = request(c)
            && r.is_ready()
        {
            if let Ok(Some(qr)) = r.generate_qr_code().await
                && let Ok(bytes) = qr.to_bytes()
            {
                *c.qr.borrow_mut() = Some(bytes);
                watch_qr(c, qr);
            }
            show(c);
            return;
        }
        rt::sleep(100).await;
    }
}

pub async fn start_sas(c: &Client) -> Result<()> {
    let r = request(c).ok_or_else(|| Error::invalid("No verification going on"))?;
    let (sas, out) = r.start_sas().await?.ok_or_else(|| Error::invalid("Emoji verification can't start now"))?;
    crypto::send_request(c, &out.into()).await?;
    watch_sas(c, sas);
    show(c);
    Ok(())
}

pub async fn confirm_sas(c: &Client, matches: bool) -> Result<()> {
    let Some(Verification::SasV1(sas)) = verification(c) else { return Err(Error::invalid("No emoji to compare")) };
    if matches {
        let (requests, sig) = sas.confirm().await?;
        for r in requests {
            crypto::send_request(c, &r.into()).await?;
        }
        if let Some(s) = sig {
            crypto::send_request(c, &s.into()).await?;
        }
    } else if let Some(r) = sas.cancel_with_code(ruma::events::key::verification::cancel::CancelCode::MismatchedSas) {
        crypto::send_request(c, &r.into()).await?;
    }
    show(c);
    Ok(())
}

pub async fn scan_qr(c: &Client, data: &[u8]) -> Result<()> {
    let r = request(c).ok_or_else(|| Error::invalid("No verification going on"))?;
    let data = matrix_sdk_crypto::matrix_sdk_qrcode::QrVerificationData::from_bytes(data).map_err(|e| Error::invalid(format!("That isn't a verification code: {e}")))?;
    let qr = r.scan_qr_code(data).await.map_err(|e| Error::Crypto(e.to_string()))?.ok_or_else(|| Error::invalid("That code can't be used now"))?;
    if let Some(out) = qr.reciprocate() {
        crypto::send_request(c, &out.into()).await?;
    }
    watch_qr(c, qr);
    show(c);
    Ok(())
}

pub async fn confirm_qr(c: &Client) -> Result<()> {
    let Some(Verification::QrV1(qr)) = verification(c) else { return Err(Error::invalid("No code was scanned")) };
    if let Some(out) = qr.confirm_scanning() {
        crypto::send_request(c, &out.into()).await?;
    }
    show(c);
    Ok(())
}

pub async fn cancel(c: &Client) -> Result<()> {
    if let Some(v) = verification(c)
        && let Some(out) = match v {
            Verification::SasV1(s) => s.cancel(),
            Verification::QrV1(q) => q.cancel(),
            _ => None,
        }
    {
        crypto::send_request(c, &out.into()).await.ok();
    } else if let Some(r) = request(c)
        && let Some(out) = r.cancel()
    {
        crypto::send_request(c, &out.into()).await.ok();
    }
    dismiss(c);
    Ok(())
}

pub fn dismiss(c: &Client) {
    *c.verification.borrow_mut() = Current::default();
    *c.qr.borrow_mut() = None;
    emit(c, json!({ "step": "idle" }));
}
