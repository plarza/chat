//! The store before this one (values encrypted one by one, in IndexedDB or a key-value table):
//! its session is carried over, so the device stays signed in with its keys, and the rest is
//! read again from the server. Remove once every device has opened this version.

use matrix_sdk_store_encryption::{EncryptedValue, StoreCipher};

use crate::api::Session;
use crate::rt;

/// The old store's session, if there's one and the key opens it.
pub async fn session(prefix: &str, key: &[u8; 32]) -> Option<Session> {
    let wrapped = rt::old_store_value(prefix, "cipher").await?;
    let cipher = StoreCipher::import_with_key(key, &wrapped).ok()?;
    let bytes = rt::old_store_value(prefix, "session").await?;
    let enc: EncryptedValue = rmp_serde::from_slice(&bytes).ok()?;
    rmp_serde::from_slice(&cipher.decrypt_value_data(enc).ok()?).ok()
}
