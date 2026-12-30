//! The engine for C (the iPhone app and its notification extension): sdk/include/chat_engine.h says what each function does.
//!
//! C calls from any thread. What waits runs on the engine's own thread, where the clients live, and is answered there: once, whatever
//! becomes of it, with no lock held and nothing borrowed, so that C may call back in. A panic is a problem of the call it was in.
//!
//! What was asked for with `Does` is done also when nobody waits for it any more, and `Looks` stops when it's cancelled. Both end with the
//! account.

use std::cell::{Cell, RefCell};
use std::collections::HashMap;
use std::ffi::{CStr, CString, c_char, c_int, c_void};
use std::future::Future;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::ptr;
use std::rc::Rc;
use std::sync::Arc;
use std::sync::atomic::{AtomicU64, Ordering};

use futures_util::FutureExt;
use futures_util::future::{AbortHandle, Abortable};

use zeroize::Zeroizing;

use crate::client::Client;
use crate::error::Error;
use crate::live::Feed;
use crate::media::Blob;
use crate::rt::{let_go, on_engine_detached};

// ---- bytes

/// Bytes C reads where they are; counted, as an `Arc` is.
pub struct ChatBytes {
    bytes: Blob,
    /// Without the 0 a text ends in.
    length: usize,
}

/// What an empty one points at.
#[repr(align(8))]
struct Nothing([u8; 8]);
static NOTHING: Nothing = Nothing([0; 8]);

/// Eight at a time, for bytes that don't lie on a multiple of 8.
struct Words(Vec<u64>, usize);

impl AsRef<[u8]> for Words {
    fn as_ref(&self) -> &[u8] {
        // SAFETY: made of at least so many bytes.
        unsafe { std::slice::from_raw_parts(self.0.as_ptr().cast(), self.1) }
    }
}

impl ChatBytes {
    fn new(bytes: Blob) -> ChatBytes {
        let length = bytes.len();
        // The system's memory always lies on 16. Bytes from elsewhere may not.
        if length > 0 && !bytes.as_ptr().addr().is_multiple_of(8) {
            let words = bytes.chunks(8).map(|c| c.iter().rev().fold(0u64, |n, b| n << 8 | u64::from(*b)).to_le()).collect();
            return ChatBytes { bytes: Blob::of(Words(words, length)), length };
        }
        ChatBytes { bytes, length }
    }

    fn text(text: String) -> ChatBytes {
        let length = text.len();
        let mut bytes = text.into_bytes();
        bytes.push(0);
        ChatBytes { length, ..ChatBytes::new(bytes.into()) }
    }

    fn out(self) -> *mut ChatBytes {
        Arc::into_raw(Arc::new(self)).cast_mut()
    }

    fn at(&self) -> *const u8 {
        if self.bytes.is_empty() { NOTHING.0.as_ptr() } else { self.bytes.as_ptr() }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_bytes_at(b: *const ChatBytes) -> *const c_void {
    // SAFETY: here and below, what C holds is what it was given.
    unsafe { b.as_ref() }.map_or(NOTHING.0.as_ptr(), ChatBytes::at).cast()
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_bytes_length(b: *const ChatBytes) -> usize {
    unsafe { b.as_ref() }.map_or(0, |b| b.length)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_bytes_hold(b: *mut ChatBytes) -> *mut ChatBytes {
    if !b.is_null() {
        unsafe { Arc::increment_strong_count(b.cast_const()) };
    }
    b
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_bytes_drop(b: *mut ChatBytes) {
    if !b.is_null() {
        now((), || unsafe { Arc::decrement_strong_count(b.cast_const()) });
    }
}

// ---- answers

#[repr(C)]
pub struct ChatProblem {
    pub message: *const c_char,
    pub code: *const c_char,
    pub body: *const c_char,
    pub status: c_int,
    pub network: bool,
    pub cancelled: bool,
}

pub type ChatDone = Option<unsafe extern "C" fn(of: *mut c_void, problem: *const ChatProblem, answer: *mut ChatBytes)>;
pub type ChatOpened = Option<unsafe extern "C" fn(of: *mut c_void, problem: *const ChatProblem, engine: *mut ChatEngine)>;
pub type ChatMedia = Option<unsafe extern "C" fn(of: *mut c_void, problem: *const ChatProblem, bytes: *mut ChatBytes, kind: *const c_char)>;

/// Whoever is told, which only means something to C.
#[derive(Clone, Copy)]
struct Of(*mut c_void);
// SAFETY: handed back as it came; what C does with it on the engine's thread is C's to know.
unsafe impl Send for Of {}

impl Of {
    fn it(self) -> *mut c_void {
        self.0
    }
}

fn text(s: &str) -> CString {
    CString::new(s).unwrap_or_else(|_| CString::new(s.replace('\0', " ")).unwrap_or_default())
}

fn at(s: &Option<CString>) -> *const c_char {
    s.as_ref().map_or(ptr::null(), |s| s.as_ptr())
}

const BROKE: &str = "Something went wrong in Chat's engine";

/// Has `then` read what went wrong.
fn say(e: &Error, then: impl FnOnce(*const ChatProblem)) {
    let message = text(&e.to_string());
    let code = e.errcode().map(text);
    let body = match e {
        Error::Server { body, .. } => serde_json::to_string(body).ok().map(|b| text(&b)),
        _ => None,
    };
    then(&ChatProblem {
        message: message.as_ptr(),
        code: at(&code),
        body: at(&body),
        status: e.status().unwrap_or(0).into(),
        network: matches!(e, Error::Network(_)),
        cancelled: matches!(e, Error::Cancelled),
    });
}

/// Who waits for an answer. It's given once: when nobody else gave it, by letting go of this.
struct Answer<T>(Option<Box<dyn FnOnce(Result<T, Error>) + Send>>);

impl<T> Answer<T> {
    fn new(f: impl FnOnce(Result<T, Error>) + Send + 'static) -> Answer<T> {
        Answer(Some(Box::new(f)))
    }
    fn give(mut self, out: Result<T, Error>) {
        if let Some(f) = self.0.take() {
            f(out);
        }
    }
}

impl<T> Drop for Answer<T> {
    fn drop(&mut self) {
        if let Some(f) = self.0.take() {
            f(Err(Error::Store(BROKE.into())));
        }
    }
}

type Got = Option<ChatBytes>;

fn to_done(done: ChatDone, of: *mut c_void) -> Answer<Got> {
    let of = Of(of);
    Answer::new(move |out: Result<Got, Error>| {
        let of = of.it();
        let Some(done) = done else { return };
        // SAFETY: C's own function, called as the header says.
        match out {
            Ok(b) => unsafe { done(of, ptr::null(), b.map_or(ptr::null_mut(), ChatBytes::out)) },
            Err(e) => say(&e, |p| unsafe { done(of, p, ptr::null_mut()) }),
        }
    })
}

// ---- what is going on, on the engine's thread

#[derive(Clone, Copy, PartialEq)]
enum Kind {
    Looks,
    Does,
    /// Waits for a watch's next update: it ends with an answer that there is none.
    Waits,
}

struct Task {
    account: u64,
    kind: Kind,
    abort: AbortHandle,
    /// Tells who waits that it's cancelled, and goes on.
    leave: Rc<dyn Fn()>,
    over: tokio::task::JoinHandle<()>,
}

struct Account {
    client: Client,
    folder: String,
}

struct Watched {
    account: u64,
    /// None once the account is closed.
    feed: Option<Result<Rc<Feed>, Error>>,
}

thread_local! {
    static ACCOUNTS: RefCell<HashMap<u64, Rc<Account>>> = RefCell::default();
    static TASKS: RefCell<HashMap<u64, Task>> = RefCell::default();
    static WATCHES: RefCell<HashMap<u64, Watched>> = RefCell::default();
}

fn number() -> u64 {
    static NEXT: AtomicU64 = AtomicU64::new(1);
    NEXT.fetch_add(1, Ordering::Relaxed)
}

fn client(account: u64) -> Result<Client, Error> {
    ACCOUNTS.with_borrow(|a| a.get(&account).map(|a| a.client.clone())).ok_or(Error::Cancelled)
}

/// Begins `work` on the engine's thread and answers what comes of it.
fn begin<T, F, Fut>(account: u64, kind: Kind, answer: Answer<T>, work: F) -> u64
where
    T: 'static,
    F: FnOnce() -> Fut + Send + 'static,
    Fut: Future<Output = Result<T, Error>> + 'static,
{
    let ticket = number();
    on_engine_detached(move || {
        let answer = Rc::new(Cell::new(Some(answer)));
        let waiting = answer.clone();
        let (abort, reg) = AbortHandle::new_pair();
        let over = tokio::task::spawn_local(async move {
            let out = Abortable::new(AssertUnwindSafe(async move { work().await }).catch_unwind(), reg).await;
            let task = TASKS.with_borrow_mut(|t| t.remove(&ticket));
            drop(task);
            if let Some(a) = waiting.take() {
                a.give(match out {
                    Ok(Ok(out)) => out,
                    Ok(Err(_)) => Err(Error::Store(BROKE.into())),
                    Err(_) => Err(Error::Cancelled),
                });
            }
        });
        let leave = Rc::new(move || {
            if let Some(a) = answer.take() {
                a.give(Err(Error::Cancelled));
            }
        });
        TASKS.with_borrow_mut(|t| t.insert(ticket, Task { account, kind, abort, leave, over }));
    });
    ticket
}

/// The same with the account's client.
fn with<T, F, Fut>(e: *const ChatEngine, kind: Kind, answer: Answer<T>, work: F) -> u64
where
    T: 'static,
    F: FnOnce(Client) -> Fut + Send + 'static,
    Fut: Future<Output = Result<T, Error>> + 'static,
{
    // SAFETY: C's engine, until it closes it.
    let id = unsafe { e.as_ref() }.map_or(0, |e| e.id);
    begin(id, kind, answer, move || async move { work(client(id)?).await })
}

/// Ends all that an account has going: first those who wait for an update hear that there's none, then the rest that it's cancelled, unless it's done in a moment.
async fn end(id: u64) -> Option<Rc<Account>> {
    let account = ACCOUNTS.with_borrow_mut(|a| a.remove(&id))?;
    let feeds: Vec<_> = WATCHES.with_borrow_mut(|w| w.values_mut().filter(|w| w.account == id).map(|w| w.feed.take()).collect());
    let tasks: Vec<Task> = TASKS.with_borrow_mut(|t| t.extract_if(|_, t| t.account == id).map(|(_, t)| t).collect());
    let (does, mut looks): (Vec<_>, Vec<_>) = tasks.into_iter().partition(|t| t.kind == Kind::Does);
    looks.sort_by_key(|t| t.kind != Kind::Waits);
    for t in looks {
        t.abort.abort();
        let _ = t.over.await;
    }
    // A message that is being stored gets there, and isn't said to have failed; whoever waits for a server is cut off.
    let until = tokio::time::Instant::now() + std::time::Duration::from_millis(64);
    for mut t in does {
        if tokio::time::timeout_at(until, &mut t.over).await.is_err() {
            t.abort.abort();
            let _ = t.over.await;
        }
    }
    drop(feeds);
    Some(account)
}

/// Runs what C asked for at once, on its own thread.
fn now<T>(otherwise: T, f: impl FnOnce() -> T) -> T {
    catch_unwind(AssertUnwindSafe(f)).unwrap_or(otherwise)
}

/// What C wrote: nothing for NULL.
unsafe fn read(s: *const c_char) -> String {
    if s.is_null() { String::new() } else { unsafe { CStr::from_ptr(s) }.to_string_lossy().into_owned() }
}

/// What may be a secret: overwritten as it goes.
unsafe fn secret(s: *const c_char) -> Zeroizing<String> {
    Zeroizing::new(unsafe { read(s) })
}

fn some(s: *const c_char) -> Option<String> {
    // SAFETY: C's text, or NULL.
    (!s.is_null()).then(|| unsafe { read(s) }).filter(|s| !s.is_empty())
}

unsafe fn list<'a, T>(at: *const T, count: usize) -> &'a [T] {
    if at.is_null() || count == 0 { &[] } else { unsafe { std::slice::from_raw_parts(at, count) } }
}

#[unsafe(no_mangle)]
pub extern "C" fn chat_cancel(ticket: u64) {
    on_engine_detached(move || {
        let task = TASKS.with_borrow(|t| t.get(&ticket).map(|t| (t.kind, t.abort.clone(), t.leave.clone())));
        match task {
            // It goes on, and still ends with its account.
            Some((Kind::Does, _, leave)) => leave(),
            Some((_, abort, _)) => abort.abort(),
            None => {}
        }
    });
}

#[unsafe(no_mangle)]
pub extern "C" fn chat_start() {
    now((), || aza_rt::start("network.aza.chat"));
}

#[unsafe(no_mangle)]
pub extern "C" fn chat_version() -> *const c_char {
    concat!(env!("CARGO_PKG_VERSION"), "\0").as_ptr().cast()
}

// ---- signing in

fn whose() -> Got {
    crate::accepted().map(|v| ChatBytes::text(v.to_string()))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_discover(server: *const c_char, done: ChatDone, of: *mut c_void) -> u64 {
    let server = unsafe { read(server) };
    begin(0, Kind::Looks, to_done(done, of), move || async move { Ok(Some(ChatBytes::text(crate::discover(&server).await?.to_string()))) })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_oauth_start(redirect: *const c_char, client: *const c_char, name: *const c_char, done: ChatDone, of: *mut c_void) -> u64 {
    unsafe { chat_oauth_start_on(redirect, client, name, ptr::null(), done, of) }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_oauth_start_on(redirect: *const c_char, client: *const c_char, name: *const c_char, on: *const c_char, done: ChatDone, of: *mut c_void) -> u64 {
    let (redirect, client, name, on) = unsafe { (read(redirect), read(client), read(name), some(on)) };
    begin(0, Kind::Looks, to_done(done, of), move || async move { Ok(Some(ChatBytes::text(crate::start_oauth_on(&redirect, &client, &name, None, on.as_deref()).await?))) })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_oauth_finish(callback: *const c_char, done: ChatDone, of: *mut c_void) -> u64 {
    let callback = unsafe { read(callback) };
    begin(0, Kind::Looks, to_done(done, of), move || async move { crate::finish_oauth(&callback).await.map(|()| whose()) })
}

#[unsafe(no_mangle)]
pub extern "C" fn chat_oauth_abort() {
    on_engine_detached(crate::abort_oauth);
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_password(user: *const c_char, password: *const c_char, device: *const c_char, done: ChatDone, of: *mut c_void) -> u64 {
    unsafe { chat_password_on(user, password, device, ptr::null(), done, of) }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_password_on(user: *const c_char, password: *const c_char, device: *const c_char, on: *const c_char, done: ChatDone, of: *mut c_void) -> u64 {
    let (user, password, device, on) = unsafe { (read(user), secret(password), read(device), some(on)) };
    begin(0, Kind::Looks, to_done(done, of), move || async move { crate::login_password_on(&user, &password, &device, on.as_deref()).await.map(|()| whose()) })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_delete_stores(folder: *const c_char, done: ChatDone, of: *mut c_void) -> u64 {
    let folder = unsafe { read(folder) };
    begin(0, Kind::Does, to_done(done, of), move || async move { crate::delete_stores(&folder).await.map(|()| None) })
}

// ---- an account

/// A signed-in account: its store open, syncing. Only its number goes to the engine's thread, where the client is.
pub struct ChatEngine {
    id: u64,
    pages: crate::store::pages::Reader,
    user: CString,
    device: CString,
    homeserver: CString,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_open(folder: *const c_char, key: *const u8, sync: bool, done: ChatOpened, of: *mut c_void) {
    let folder = unsafe { read(folder) };
    let key = Zeroizing::new(unsafe { list(key, 32) }.to_vec());
    let of = Of(of);
    let answer = Answer::new(move |out: Result<Box<ChatEngine>, Error>| {
        let of = of.it();
        // SAFETY: C's own function, called as the header says.
        match (out, done) {
            (Ok(e), Some(done)) => unsafe { done(of, ptr::null(), Box::into_raw(e)) },
            (Err(e), Some(done)) => say(&e, |p| unsafe { done(of, p, ptr::null_mut()) }),
            _ => {}
        }
    });
    begin(0, Kind::Does, answer, move || async move {
        // Whatever went wrong, also a panic: its files are closed before anyone hears.
        let opened = AssertUnwindSafe(crate::open(&folder, &key, sync)).catch_unwind().await;
        let client = match opened.unwrap_or_else(|_| Err(Error::Store(BROKE.into()))) {
            Ok(c) => c,
            Err(e) => {
                let_go(&folder).await;
                return Err(e);
            }
        };
        let id = number();
        let engine = ChatEngine { id, pages: client.pages.reader.clone(), user: text(&client.me), device: text(&client.device), homeserver: text(&client.api.hs) };
        ACCOUNTS.with_borrow_mut(|a| a.insert(id, Rc::new(Account { client, folder })));
        Ok(Box::new(engine))
    });
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_user(e: *const ChatEngine) -> *const c_char {
    unsafe { e.as_ref() }.map_or(ptr::null(), |e| e.user.as_ptr())
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_device(e: *const ChatEngine) -> *const c_char {
    unsafe { e.as_ref() }.map_or(ptr::null(), |e| e.device.as_ptr())
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_homeserver(e: *const ChatEngine) -> *const c_char {
    unsafe { e.as_ref() }.map_or(ptr::null(), |e| e.homeserver.as_ptr())
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_wake(e: *mut ChatEngine) {
    let Some(id) = unsafe { e.as_ref() }.map(|e| e.id) else { return };
    on_engine_detached(move || {
        if let Ok(c) = client(id) {
            crate::wake(&c);
        }
    });
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_close(e: *mut ChatEngine, done: ChatDone, of: *mut c_void) {
    let id = unsafe { gone(e) };
    begin(0, Kind::Does, to_done(done, of), move || async move {
        if let Some(a) = end(id).await {
            crate::shut(&a.client, &a.folder).await;
        }
        Ok(None)
    });
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_logout(e: *mut ChatEngine, folder: *const c_char, done: ChatDone, of: *mut c_void) {
    let folder = unsafe { read(folder) };
    let id = unsafe { gone(e) };
    begin(0, Kind::Does, to_done(done, of), move || async move {
        let a = end(id).await.ok_or(Error::NotSignedIn)?;
        crate::logout(&a.client, if folder.is_empty() { &a.folder } else { &folder }).await.map(|()| None)
    });
}

/// C has no engine any more: only its number is left.
unsafe fn gone(e: *mut ChatEngine) -> u64 {
    if e.is_null() {
        return 0;
    }
    let e = unsafe { Box::from_raw(e) };
    e.id
}

/// An answer in JSON; none for `null`.
fn json(s: String) -> Got {
    (s != "null" && !s.is_empty()).then(|| ChatBytes::text(s))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_call(e: *mut ChatEngine, method: *const c_char, arg: *const c_char, done: ChatDone, of: *mut c_void) -> u64 {
    let (method, arg) = unsafe { (read(method), secret(arg)) };
    with(e, Kind::Does, to_done(done, of), move |c| async move { Ok(json(crate::call(&c, &method, &arg).await?)) })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_list(e: *mut ChatEngine, method: *const c_char, arg: *const c_char, done: ChatDone, of: *mut c_void) -> u64 {
    unsafe { list_as(e, method, arg, false, done, of) }
}

/// # Safety
/// As `chat_list`. `js`: as JavaScript gets it, for the tests: their reader is the web app's.
pub unsafe fn list_as(e: *mut ChatEngine, method: *const c_char, arg: *const c_char, js: bool, done: ChatDone, of: *mut c_void) -> u64 {
    let (method, arg) = unsafe { (read(method), read(arg)) };
    with(e, Kind::Looks, to_done(done, of), move |c| async move { Ok(Some(ChatBytes::new(crate::list(&c, &method, &arg, js).await?.into()))) })
}

// ---- watching

/// Something watched, by its number on the engine's thread.
pub struct ChatWatch {
    id: u64,
    account: u64,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_watch(e: *mut ChatEngine, topic: *const c_char) -> *mut ChatWatch {
    let topic = unsafe { read(topic) };
    let account = unsafe { e.as_ref() }.map_or(0, |e| e.id);
    let id = number();
    on_engine_detached(move || {
        // A closed account's has ended before it began.
        let feed = client(account).ok().map(|c| catch_unwind(AssertUnwindSafe(|| Feed::open(&c, &topic).map(Rc::new))).unwrap_or_else(|_| Err(Error::Store(BROKE.into()))));
        WATCHES.with_borrow_mut(|w| w.insert(id, Watched { account, feed }));
    });
    Box::into_raw(Box::new(ChatWatch { id, account }))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_next(w: *mut ChatWatch, done: ChatDone, of: *mut c_void) {
    unsafe { next_as(w, false, done, of) }
}

/// # Safety
/// As `chat_next`, and `js` as in `list_as`.
pub unsafe fn next_as(w: *mut ChatWatch, js: bool, done: ChatDone, of: *mut c_void) {
    let told = to_done(done, of);
    // Cut off, it has ended.
    let answer = Answer::new(move |out: Result<Got, Error>| told.give(if matches!(out, Err(Error::Cancelled)) { Ok(None) } else { out }));
    let (id, account) = unsafe { w.as_ref() }.map_or((0, 0), |w| (w.id, w.account));
    begin(account, Kind::Waits, answer, move || async move {
        let Some(feed) = WATCHES.with_borrow(|w| w.get(&id).and_then(|w| w.feed.clone())) else { return Ok(None) };
        Ok(feed?.next(js).await?.map(|b| ChatBytes::new(b.into())))
    });
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_watch_end(w: *mut ChatWatch) {
    if w.is_null() {
        return;
    }
    let id = unsafe { Box::from_raw(w) }.id;
    on_engine_detached(move || {
        let watched = WATCHES.with_borrow_mut(|w| w.remove(&id));
        if let Some(Watched { feed: Some(Ok(feed)), .. }) = watched {
            feed.end();
        }
    });
}

// ---- read at once

fn found(read: aza_store::Pending<Vec<u8>>) -> *mut ChatBytes {
    read.wait().map_or(ptr::null_mut(), |b| ChatBytes::new(b.into()).out())
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_page_table(e: *mut ChatEngine, room: *const c_char, below: i64, only: *const i64, count: usize) -> *mut ChatBytes {
    now(ptr::null_mut(), || {
        let Some(e) = (unsafe { e.as_ref() }) else { return ptr::null_mut() };
        let only = (!only.is_null()).then(|| unsafe { list(only, count) }.to_vec());
        found(e.pages.table(unsafe { read(room) }, below, only, false))
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_pages(e: *mut ChatEngine, room: *const c_char, at: *const i64, count: usize) -> *mut ChatBytes {
    now(ptr::null_mut(), || {
        let Some(e) = (unsafe { e.as_ref() }) else { return ptr::null_mut() };
        found(e.pages.pages(unsafe { read(room) }, unsafe { list(at, count) }.to_vec(), false))
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_find_page(e: *mut ChatEngine, room: *const c_char, event: *const c_char, ms: u64, page: *mut i64) -> bool {
    now(false, || {
        let Some(e) = (unsafe { e.as_ref() }) else { return false };
        let event = (!event.is_null()).then(|| unsafe { read(event) });
        let Ok(Some(at)) = e.pages.find(unsafe { read(room) }, event, ms).wait() else { return false };
        if !page.is_null() {
            unsafe { *page = at };
        }
        true
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_preview(e: *mut ChatEngine, source: *const c_char) -> *mut ChatBytes {
    now(ptr::null_mut(), || {
        let Some(e) = (unsafe { e.as_ref() }) else { return ptr::null_mut() };
        let small = e.pages.preview(&unsafe { read(source) }).wait().ok().flatten();
        small.map_or(ptr::null_mut(), |b| ChatBytes::new(b.into()).out())
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_measured(e: *mut ChatEngine, room: *const c_char, look: *const c_char, at: *const i64, heights: *const f64, count: usize) {
    now((), || {
        let Some(e) = (unsafe { e.as_ref() }) else { return };
        let (at, heights) = unsafe { (list(at, count), list(heights, count)) };
        e.pages.measured(unsafe { read(room) }, unsafe { read(look) }, at.iter().copied().zip(heights.iter().copied()).collect());
    });
}

// ---- media

/// Bytes C lends. The last to let go of them has C told, on the engine's thread: whoever that is may hold a lock.
#[repr(C)]
pub struct ChatGiven {
    pub at: *const c_void,
    pub length: usize,
    pub free: Option<unsafe extern "C" fn(of: *mut c_void)>,
    pub of: *mut c_void,
}
// SAFETY: nobody writes to them until they're given back.
unsafe impl Send for ChatGiven {}
unsafe impl Sync for ChatGiven {}

impl AsRef<[u8]> for ChatGiven {
    fn as_ref(&self) -> &[u8] {
        unsafe { list(self.at.cast(), self.length) }
    }
}

impl Drop for ChatGiven {
    fn drop(&mut self) {
        if let Some(free) = self.free.take() {
            let of = Of(self.of);
            on_engine_detached(move || unsafe { free(of.it()) });
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_media(e: *mut ChatEngine, source: *const c_char, side: u32, animated: bool, again: bool, done: ChatMedia, of: *mut c_void) -> u64 {
    let source = unsafe { read(source) };
    let of = Of(of);
    let answer = Answer::new(move |out: Result<crate::media::Fetched, Error>| {
        let of = of.it();
        let Some(done) = done else { return };
        // SAFETY: C's own function, called as the header says.
        match out {
            Ok((bytes, kind)) => {
                let kind = kind.as_deref().map(text);
                unsafe { done(of, ptr::null(), ChatBytes::new(bytes).out(), at(&kind)) }
            }
            Err(e) => say(&e, |p| unsafe { done(of, p, ptr::null_mut(), ptr::null()) }),
        }
    });
    with(e, Kind::Looks, answer, move |c| async move { crate::media(&c, &source, (side > 0).then_some((side, side, animated)), again).await })
}

type Arrives = unsafe extern "C" fn(of: *mut c_void, so_far: u64, length: u64);

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_media_to(e: *mut ChatEngine, source: *const c_char, path: *const c_char, got: Option<Arrives>, done: ChatDone, of: *mut c_void) -> u64 {
    let (source, path) = unsafe { (read(source), read(path)) };
    let told = Of(of);
    with(e, Kind::Looks, to_done(done, of), move |c| async move {
        let of = told.it();
        // SAFETY: C's own function, called as the header says.
        crate::arriving::into_file(&c, &source, &path, |so_far, length| if let Some(f) = got { unsafe { f(of, so_far, length) } }).await.map(|()| None)
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_upload(e: *mut ChatEngine, bytes: ChatGiven, kind: *const c_char, done: ChatDone, of: *mut c_void) -> u64 {
    let (bytes, kind) = (Blob::of(bytes), unsafe { read(kind) });
    with(e, Kind::Looks, to_done(done, of), move |c| async move {
        let to = crate::media::upload_bytes(&c, &bytes, &kind, None, Some((Rc::new(|_| {}), ""))).await?;
        Ok(Some(ChatBytes::text(to)))
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_send_file(e: *mut ChatEngine, arg: *const c_char, bytes: ChatGiven, thumbnail: ChatGiven, done: ChatDone, of: *mut c_void) -> u64 {
    let arg = unsafe { read(arg) };
    let small = !thumbnail.at.is_null();
    let (bytes, thumbnail) = (Blob::of(bytes), Blob::of(thumbnail));
    with(e, Kind::Does, to_done(done, of), move |c| async move {
        let a: serde_json::Value = serde_json::from_str(&arg)?;
        crate::ops::send_attachment(&c, a, bytes, small.then_some(thumbnail)).await.map(|()| None)
    })
}

// ---- small pictures

type Shrink = unsafe extern "C" fn(picture: *const u8, length: usize, out_length: *mut usize) -> *mut u8;
struct Shrinks(Shrink);

impl crate::history::pictures::Shrink for Shrinks {
    fn shrink(&self, bytes: &[u8]) -> Option<Vec<u8>> {
        let mut length = 0;
        // SAFETY: C's own function; what it answers is from malloc and so long.
        unsafe {
            let small = (self.0)(bytes.as_ptr(), bytes.len(), &mut length);
            if small.is_null() {
                return None;
            }
            let out = list(small.cast_const(), length).to_vec();
            libc::free(small.cast());
            Some(out)
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn chat_shrink_with(shrink: Option<Shrink>) {
    if let Some(f) = shrink {
        now((), || crate::history::pictures::shrink_with(Arc::new(Shrinks(f))));
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn chat_fetch_pictures(allowed: c_int) {
    use crate::history::pictures::Allowed;
    now((), || {
        crate::history::pictures::allow(match allowed {
            0 => Allowed::Nothing,
            1 => Allowed::Small,
            _ => Allowed::All,
        });
    });
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn chat_blurhash(rgba: *const u8, w: u32, h: u32, out: *mut c_char) -> bool {
    now(false, || {
        let Some(length) = (w as usize).checked_mul(h as usize).and_then(|n| n.checked_mul(4)) else { return false };
        let Some(hash) = crate::blurhash::encode(unsafe { list(rgba, length) }, w as usize, h as usize) else { return false };
        if out.is_null() || hash.len() >= 128 {
            return false;
        }
        unsafe {
            ptr::copy_nonoverlapping(hash.as_ptr().cast(), out, hash.len());
            *out.add(hash.len()) = 0;
        }
        true
    })
}
