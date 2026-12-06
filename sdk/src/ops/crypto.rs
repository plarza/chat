//! Recovery, identity reset and verifying devices.

use serde_json::{Value, json};

use super::opt;
use crate::client::Client;
use crate::error::Result;
use crate::crypto::{recovery, verify};


pub(super) async fn call(c: &Client, method: &str, a: &Value) -> Result<Option<Value>> {
    let _me = c.me.clone();
    Ok(Some(match method {
        "recover" => {
            recovery::recover(c, a.as_str().unwrap_or_default()).await?;
            Value::Null
        }
        "enableRecovery" => json!(recovery::enable(c, a.as_str()).await?),
        "resetRecoveryKey" => json!(recovery::reset_key(c).await?),
        "resetIdentity" => recovery::reset_identity(c).await?,
        "confirmIdentityReset" => {
            recovery::confirm_reset(c, opt(a, "password")).await?;
            Value::Null
        }
        "cancelIdentityReset" => {
            recovery::cancel_reset(c);
            Value::Null
        }
        "requestVerification" => {
            verify::request_verification(c, a.as_str().map(str::to_owned)).await?;
            Value::Null
        }
        "acceptVerification" => {
            verify::accept(c).await?;
            Value::Null
        }
        "startSas" => {
            verify::start_sas(c).await?;
            Value::Null
        }
        "scanQr" => {
            let bytes: Vec<u8> = match &a {
                Value::Array(x) => x.iter().filter_map(|n| n.as_u64().map(|n| n as u8)).collect(),
                Value::Object(o) => {
                    let mut v: Vec<(usize, u8)> = o.iter().filter_map(|(k, n)| Some((k.parse().ok()?, n.as_u64()? as u8))).collect();
                    v.sort();
                    v.into_iter().map(|x| x.1).collect()
                }
                _ => vec![],
            };
            verify::scan_qr(c, &bytes).await?;
            Value::Null
        }
        "confirmQr" => {
            verify::confirm_qr(c).await?;
            Value::Null
        }
        "confirmSas" => {
            verify::confirm_sas(c, a.as_bool().unwrap_or(false)).await?;
            Value::Null
        }
        "cancelVerification" => {
            verify::cancel(c).await?;
            Value::Null
        }
        "dismissVerification" => {
            verify::dismiss(c);
            Value::Null
        }
        _ => return Ok(None),
    }))
}
