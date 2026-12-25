//! Lifetime of a single open store. Background operations belong to this account,
//! including work scheduled by another operation. No executor-global cancellation.
use crate::rt;
use futures_channel::oneshot;
use futures_util::future::{AbortHandle, Abortable};
use std::cell::{Cell, RefCell};
use std::collections::HashMap;
use std::future::Future;
use std::rc::Rc;

pub struct Runtime {
    next: Cell<u64>,
    observers: RefCell<HashMap<String, Vec<oneshot::Sender<()>>>>,
    pub keys: Cell<u64>,
    jobs: RefCell<HashMap<u64, AbortHandle>>,
    closed: Cell<bool>,
    poll_key: String,
    retry: RefCell<Option<oneshot::Sender<()>>>,
}

impl Runtime {
    pub fn new() -> Rc<Self> {
        use std::sync::atomic::{AtomicU64, Ordering};
        static NEXT: AtomicU64 = AtomicU64::new(1);
        Rc::new(Self {
            next: Cell::new(0),
            observers: Default::default(),
            keys: Default::default(),
            jobs: RefCell::default(),
            closed: Cell::new(false),
            poll_key: format!("chat-sync-{}", NEXT.fetch_add(1, Ordering::Relaxed)),
            retry: RefCell::default(),
        })
    }

    pub fn spawn(self: Rc<Self>, work: impl Future<Output = ()> + 'static) {
        if self.closed.get() {
            return;
        }
        let id = self.next.get();
        self.next.set(id + 1);
        let (cancel, reg) = AbortHandle::new_pair();
        self.jobs.borrow_mut().insert(id, cancel);
        rt::spawn(async move {
            let _ = Abortable::new(work, reg).await;
            self.jobs.borrow_mut().remove(&id);
        });
    }

    pub fn key(&self) -> &str {
        &self.poll_key
    }

    pub fn wake(&self) {
        rt::abort(self.key());
        if let Some(tx) = self.retry.take() {
            let _ = tx.send(());
        }
    }

    pub async fn pause(&self, ms: u64) {
        let (tx, rx) = oneshot::channel();
        self.retry.replace(Some(tx));
        let _ = futures_util::future::select(rx, Box::pin(rt::sleep(ms))).await;
        self.retry.take();
    }

    pub fn signal(&self, key: &str) {
        if let Some(group) = self.observers.borrow_mut().remove(key) {
            for tx in group {
                let _ = tx.send(());
            }
        }
    }

    pub fn keys_changed(&self) {
        self.keys.set(self.keys.get() + 1);
        self.signal("keys");
    }

    pub async fn until(&self, key: &str, ms: u64, ready: impl Fn() -> bool) {
        if ready() {
            return;
        }
        let changes = async {
            while !self.closed.get() && !ready() {
                let (tx, rx) = oneshot::channel();
                self.observers
                    .borrow_mut()
                    .entry(key.to_owned())
                    .or_default()
                    .push(tx);
                if rx.await.is_err() {
                    break;
                }
            }
        };
        drop(futures_util::future::select(Box::pin(changes), Box::pin(rt::sleep(ms))).await);
        let mut observers = self.observers.borrow_mut();
        if let Some(group) = observers.get_mut(key) {
            group.retain(|tx| !tx.is_canceled());
            if group.is_empty() {
                observers.remove(key);
            }
        }
    }

    /// Waits this long, or until the key is signalled.
    pub async fn rest(&self, key: &str, ms: u64) {
        if self.closed.get() {
            return;
        }
        let (tx, rx) = oneshot::channel();
        self.observers.borrow_mut().entry(key.to_owned()).or_default().push(tx);
        drop(futures_util::future::select(rx, Box::pin(rt::sleep(ms))).await);
        if let Some(group) = self.observers.borrow_mut().get_mut(key) {
            group.retain(|tx| !tx.is_canceled());
        }
    }

    pub fn is_closed(&self) -> bool {
        self.closed.get()
    }

    pub fn shutdown(&self) {
        if self.closed.replace(true) {
            return;
        }
        self.wake();
        self.observers.borrow_mut().clear();
        for (_, job) in self.jobs.take() {
            job.abort()
        }
    }
}

#[cfg(all(test, not(target_arch = "wasm32")))]
mod tests {
    use super::*;
    #[test]
    fn shutdown_is_local_and_final() {
        futures::executor::block_on(rt::on_engine(|| {
            Box::pin(async {
                let a = Runtime::new();
                let b = Runtime::new();
                assert_ne!(a.key(), b.key());
                let count = Rc::new(Cell::new(0));
                for owner in [&a, &b] {
                    let count = count.clone();
                    owner.clone().spawn(async move {
                        count.set(count.get() + 1);
                    });
                }
                a.shutdown();
                assert!(a.is_closed());
                assert!(!b.is_closed());
                a.clone().spawn(async { panic!("started after shutdown") });
                tokio::task::yield_now().await;
                assert_eq!(count.get(), 1);
                assert!(a.jobs.borrow().is_empty());
                assert!(b.jobs.borrow().is_empty());
            })
        }))
        .unwrap();
    }

    #[test]
    fn a_rest_lasts_until_its_end_or_the_signal() {
        futures::executor::block_on(rt::on_engine(|| {
            Box::pin(async {
                let r = Runtime::new();
                let t = rt::monotonic();
                r.rest("key", 64).await;
                assert!(rt::monotonic() - t >= 60.0);
                let other = r.clone();
                r.clone().spawn(async move { other.signal("key") });
                let t = rt::monotonic();
                r.rest("key", 60_000).await;
                assert!(rt::monotonic() - t < 1_000.0);
            })
        }))
        .unwrap();
    }
}
