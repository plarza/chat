use serde_json::Value;

/// Everything that can go wrong, classified once where it happens.
#[derive(Clone, Debug, thiserror::Error)]
pub enum Error {
    /// No answer: offline, refused, or timed out. Worth trying again.
    #[error("{0}")]
    Network(String),
    /// The server answered with an error.
    #[error("{}", server_message(.errcode, .message, *.status))]
    Server { status: u16, errcode: String, message: String, retry_after_ms: Option<u64>, body: Value },
    #[error("{0}")]
    Crypto(String),
    #[error("{0}")]
    Store(String),
    #[error("This device has no room left")]
    Full,
    #[error("{0}")]
    Invalid(String),
    #[error("Not signed in")]
    NotSignedIn,
    /// The session's token was revoked or expired for good: signed out.
    #[error("Your server signed you out")]
    SignedOut { soft: bool },
    #[error("Cancelled")]
    Cancelled,
}

fn server_message(errcode: &str, message: &str, status: u16) -> String {
    let m = message.trim().trim_end_matches('.');
    if !m.is_empty() {
        m.to_owned()
    } else if !errcode.is_empty() {
        errcode.to_owned()
    } else {
        format!("Request failed ({status})")
    }
}

impl Error {
    pub fn errcode(&self) -> Option<&str> {
        match self {
            Error::Server { errcode, .. } => Some(errcode),
            _ => None,
        }
    }
    pub fn status(&self) -> Option<u16> {
        match self {
            Error::Server { status, .. } => Some(*status),
            _ => None,
        }
    }
    /// Worth trying again later: no answer, a server error, or a rate limit.
    pub fn is_transient(&self) -> bool {
        match self {
            Error::Network(_) => true,
            Error::Server { status, errcode, .. } => *status >= 500 || *status == 429 || *status == 408 || errcode == "M_LIMIT_EXCEEDED",
            _ => false,
        }
    }
    pub fn invalid(m: impl Into<String>) -> Self {
        Error::Invalid(m.into())
    }
}

impl From<serde_json::Error> for Error {
    fn from(e: serde_json::Error) -> Self {
        Error::Invalid(format!("Malformed data: {e}"))
    }
}

impl From<aza_store::Error> for Error {
    fn from(e: aza_store::Error) -> Self {
        match e {
            aza_store::Error::Cancelled => Error::Cancelled,
            aza_store::Error::Full => Error::Full,
            e => Error::Store(e.to_string()),
        }
    }
}

impl From<matrix_sdk_crypto::CryptoStoreError> for Error {
    fn from(e: matrix_sdk_crypto::CryptoStoreError) -> Self {
        Error::Crypto(e.to_string())
    }
}

impl From<matrix_sdk_crypto::OlmError> for Error {
    fn from(e: matrix_sdk_crypto::OlmError) -> Self {
        Error::Crypto(e.to_string())
    }
}

impl From<matrix_sdk_crypto::MegolmError> for Error {
    fn from(e: matrix_sdk_crypto::MegolmError) -> Self {
        Error::Crypto(e.to_string())
    }
}

#[cfg(target_arch = "wasm32")]
impl From<Error> for wasm_bindgen::JsValue {
    fn from(e: Error) -> Self {
        let err = js_sys::Error::new(&e.to_string());
        if let Some(code) = e.errcode() {
            let _ = js_sys::Reflect::set(&err, &"errcode".into(), &code.into());
        }
        if let Some(s) = e.status() {
            let _ = js_sys::Reflect::set(&err, &"status".into(), &(s as f64).into());
        }
        if matches!(e, Error::Network(_)) {
            let _ = js_sys::Reflect::set(&err, &"network".into(), &true.into());
        }
        if let Error::Server { body, .. } = &e
            && let Ok(s) = serde_json::to_string(body)
        {
            let _ = js_sys::Reflect::set(&err, &"body".into(), &js_sys::JSON::parse(&s).unwrap_or(wasm_bindgen::JsValue::NULL));
        }
        err.into()
    }
}

pub type Result<T, E = Error> = std::result::Result<T, E>;
