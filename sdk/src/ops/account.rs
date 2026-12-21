//! Your profile, presence, account data, who you ignore, and the raw Matrix API.

use std::collections::BTreeSet;

use serde_json::{Value, json};

use super::s;
use crate::client::Client;
use crate::error::{Error, Result};
use crate::api;


pub(super) async fn call(c: &Client, method: &str, a: &Value) -> Result<Option<Value>> {
    let me = c.me.clone();
    Ok(Some(match method {
        "accountUrl" => json!(c.api.session().oauth.and_then(|o| o.account_management_uri)),
        "setDisplayName" => {
            let name = a.as_str().unwrap_or_default();
            // Shown at once; put back if the server refuses.
            let was = c.profile.borrow_mut().0.replace(name.to_owned());
            c.emit_session();
            if let Err(e) = c.api.put(&format!("/_matrix/client/v3/profile/{}/displayname", api::encode(&me)), &json!({ "displayname": name })).await {
                c.profile.borrow_mut().0 = was;
                c.emit_session();
                return Err(e);
            }
            Value::Null
        }
        "setAvatarUrl" => {
            let url = s(a, "url")?;
            let was = c.profile.borrow_mut().1.replace(url.to_owned());
            c.emit_session();
            if let Err(e) = c.api.put(&format!("/_matrix/client/v3/profile/{}/avatar_url", api::encode(&me)), &json!({ "avatar_url": url })).await {
                c.profile.borrow_mut().1 = was;
                c.emit_session();
                return Err(e);
            }
            Value::Null
        }
        "setPresence" => {
            let state = a.as_str().unwrap_or("online");
            c.api.put(&format!("/_matrix/client/v3/presence/{}/status", api::encode(&me)), &json!({ "presence": state })).await?;
            Value::Null
        }
        "getAccountData" => c.account_data(a.as_str().unwrap_or_default()).unwrap_or(Value::Null),
        "setAccountData" => {
            c.put_account_data(s(a, "type")?, a["content"].clone()).await?;
            Value::Null
        }

        "ignoreUser" | "unignoreUser" => {
            let user = a.as_str().unwrap_or_default();
            c.edit_account_data("m.ignored_user_list", |current| {
                let mut list = current.and_then(Value::as_object).cloned().unwrap_or_default();
                let mut ignored = list.get("ignored_users").and_then(Value::as_object).cloned().unwrap_or_default();
                if method == "ignoreUser" {
                    ignored.insert(user.to_owned(), json!({}));
                } else {
                    ignored.remove(user);
                }
                list.insert("ignored_users".to_owned(), Value::Object(ignored));
                Value::Object(list)
            }).await?;
            let all: BTreeSet<String> = c.rooms.borrow().keys().cloned().collect();
            c.refresh(&all);
            Value::Null
        }
        "ignoredUsers" => json!(c.derived().ignored.iter().collect::<Vec<_>>()),
        "api" => {
            let m = s(a, "method")?;
            let p = s(a, "path")?;
            if !p.starts_with("/_matrix/") {
                return Err(Error::invalid("Only Matrix API paths"));
            }
            let body = a.get("body").filter(|b| !b.is_null());
            c.api.json(m, p, body).await?
        }
        _ => return Ok(None),
    }))
}
