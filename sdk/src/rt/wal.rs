//! A write combiner for the browser's single-owner SQLite WAL.
//!
//! A synchronous OPFS call is expensive even for a 24-byte frame header.
//! Collect only adjacent, *non-commit* frames. Forward every commit header,
//! commit page, sync and other barrier before returning to SQLite. Unrecognized
//! writes pass straight through. The log format, cipher and sync policy stay
//! SQLite's. https://www.sqlite.org/fileformat2.html#walformat
use rusqlite::{Connection, ffi::*};
use std::ffi::{c_int, c_void};
use std::ptr;

const HEADER: i64 = 32;
const FRAME: i64 = 24;
const WRITE_LIMIT: usize = 64 * 1024;
const CACHE_LIMIT: usize = 2 * 1024 * 1024;

/// Bytes preceding `sent` are on disk and can serve checkpoint reads. A
/// backwards write (log restart, rollback, header rewrite) resets the span.
struct Span {
    page: i64,
    base: i64,
    sent: usize,
    bytes: Vec<u8>,
}

impl Span {
    fn new(page: i64) -> Self {
        Self {
            page,
            base: 0,
            sent: 0,
            bytes: Vec::new(),
        }
    }

    fn clear(&mut self) {
        self.sent = 0;
        self.bytes.clear();
    }

    fn flush(&mut self, write: &mut impl FnMut(i64, &[u8]) -> c_int) -> c_int {
        if self.sent == self.bytes.len() {
            return SQLITE_OK;
        }
        // A SQLite VFS may support only a single maximum-sized page
        // per call. Never send it a larger chunk, even with 64 KiB pages.
        for chunk in self.bytes[self.sent..].chunks(WRITE_LIMIT) {
            let status = write(self.base + self.sent as i64, chunk);
            if status != SQLITE_OK {
                // Never retry a failed operation behind SQLite's back.
                self.clear();
                return status;
            }
            self.sent += chunk.len();
        }
        SQLITE_OK
    }

    fn put(&mut self, at: i64, data: &[u8], mut write: impl FnMut(i64, &[u8]) -> c_int) -> c_int {
        let contiguous = self.base.checked_add(self.bytes.len() as i64) == Some(at);
        let slot = (at - HEADER).rem_euclid(self.page + FRAME);
        let non_commit =
            at >= HEADER && slot == 0 && data.len() == FRAME as usize && data[4..8] == [0; 4];
        let payload = contiguous
            && slot == FRAME
            && data.len() == self.page as usize
            && self.sent < self.bytes.len();
        if !non_commit && !payload {
            let status = self.flush(&mut write);
            if status != SQLITE_OK {
                return status;
            }
            if !contiguous || self.bytes.len() + data.len() > CACHE_LIMIT {
                self.clear();
                self.base = at;
            }
            let result = write(at, data);
            if result == SQLITE_OK && data.len() <= CACHE_LIMIT {
                self.bytes.extend_from_slice(data);
                self.sent = self.bytes.len();
            } else {
                self.clear();
            }
            return result;
        }
        if !contiguous || self.bytes.len() + data.len() > CACHE_LIMIT {
            let status = self.flush(&mut write);
            if status != SQLITE_OK {
                return status;
            }
            self.clear();
            self.base = at;
        }
        self.bytes.extend_from_slice(data);
        if payload && self.bytes.len() - self.sent >= WRITE_LIMIT {
            return self.flush(&mut write);
        }
        SQLITE_OK
    }

    fn get(&self, at: i64, size: usize) -> Option<&[u8]> {
        let offset = usize::try_from(at.checked_sub(self.base)?).ok()?;
        self.bytes.get(offset..offset.checked_add(size)?)
    }
}

// SQLite owns sqlite3_file and the original method table. Only this file's
// pointer changes. The replacement table is the first field of one allocation
// that lives until xClose. The OPFS pool and native tests both use EXCLUSIVE
// locking, one connection, no mmap and serialized calls on the owning thread.
#[repr(C)]
struct Journal {
    methods: sqlite3_io_methods,
    original: *const sqlite3_io_methods,
    span: Span,
}

pub(super) fn install(db: &Connection) -> rusqlite::Result<bool> {
    let mode: String = db.query_row("PRAGMA journal_mode", [], |r| r.get(0))?;
    let locking: String = db.query_row("PRAGMA locking_mode", [], |r| r.get(0))?;
    if mode != "wal" || locking != "exclusive" {
        return Ok(false);
    }
    // Force lazy WAL open before requesting the file from the pager.
    db.execute_batch("PRAGMA mmap_size=0; PRAGMA user_version;")?;
    let page: i64 = db.query_row("PRAGMA page_size", [], |r| {
        // SQLCipher exposes its page size as decimal text.
        Ok(match r.get_ref(0)? {
            rusqlite::types::ValueRef::Integer(n) => n,
            value => value
                .as_str()
                .ok()
                .and_then(|v| v.parse().ok())
                .unwrap_or(0),
        })
    })?;
    if !(512..=65536).contains(&page) || !(page as u64).is_power_of_two() {
        return Ok(false);
    }
    let mut file: *mut sqlite3_file = ptr::null_mut();
    // SAFETY: SQLite's JOURNAL_POINTER writes a borrowed sqlite3_file* into
    // the supplied slot. The connection is live and exclusively held here.
    unsafe {
        let status = sqlite3_file_control(
            db.handle(),
            c"main".as_ptr(),
            SQLITE_FCNTL_JOURNAL_POINTER,
            ptr::addr_of_mut!(file).cast(),
        );
        if status != SQLITE_OK || file.is_null() || (*file).pMethods.is_null() {
            return Ok(false);
        }
        let original = (*file).pMethods;
        let mut methods = *original;
        if methods.xWrite.is_none()
            || methods.xRead.is_none()
            || methods.xSync.is_none()
            || methods.xFileSize.is_none()
            || methods.xTruncate.is_none()
            || methods.xClose.is_none()
            || methods
                .xClose
                .is_some_and(|f| std::ptr::fn_addr_eq(f, close as unsafe extern "C" fn(_) -> _))
        {
            return Ok(false);
        }
        methods.xWrite = Some(write);
        methods.xRead = Some(read);
        methods.xFileSize = Some(size);
        methods.xTruncate = Some(truncate);
        methods.xSync = Some(sync);
        methods.xClose = Some(close);
        let journal = Box::new(Journal {
            methods,
            original,
            span: Span::new(page),
        });
        (*file).pMethods = Box::into_raw(journal).cast();
    }
    Ok(true)
}

type File = *mut sqlite3_file;

// SAFETY for the callbacks below: SQLite invokes these only through a live
// Journal.methods table. Its file, argument buffers and base VFS outlive
// the call. Original OPFS operations do not call back into this journal.
unsafe fn journal<'a>(file: File) -> &'a mut Journal {
    unsafe { &mut *(*file).pMethods.cast_mut().cast::<Journal>() }
}

fn sink(file: File, original: *const sqlite3_io_methods) -> impl FnMut(i64, &[u8]) -> c_int {
    move |offset, bytes| unsafe {
        ((*original).xWrite.unwrap())(file, bytes.as_ptr().cast(), bytes.len() as c_int, offset)
    }
}

unsafe extern "C" fn write(file: File, data: *const c_void, count: c_int, at: i64) -> c_int {
    if at < 0 || count <= 0 || data.is_null() {
        return SQLITE_IOERR_WRITE;
    }
    let j = unsafe { journal(file) };
    let data = unsafe { std::slice::from_raw_parts(data.cast(), count as usize) };
    j.span.put(at, data, sink(file, j.original))
}

unsafe extern "C" fn read(file: File, out: *mut c_void, count: c_int, at: i64) -> c_int {
    if at < 0 || count <= 0 || out.is_null() {
        return SQLITE_IOERR_READ;
    }
    let j = unsafe { journal(file) };
    if let Some(bytes) = j.span.get(at, count as usize) {
        unsafe { ptr::copy_nonoverlapping(bytes.as_ptr(), out.cast(), bytes.len()) };
        return SQLITE_OK;
    }
    let status = j.span.flush(&mut sink(file, j.original));
    if status != SQLITE_OK {
        return status;
    }
    unsafe { ((*j.original).xRead.unwrap())(file, out, count, at) }
}

unsafe extern "C" fn size(file: File, out: *mut i64) -> c_int {
    let j = unsafe { journal(file) };
    let status = j.span.flush(&mut sink(file, j.original));
    if status != SQLITE_OK {
        return status;
    }
    unsafe { ((*j.original).xFileSize.unwrap())(file, out) }
}

unsafe extern "C" fn truncate(file: File, length: i64) -> c_int {
    let j = unsafe { journal(file) };
    let status = j.span.flush(&mut sink(file, j.original));
    if status != SQLITE_OK {
        return status;
    }
    j.span.clear();
    unsafe { ((*j.original).xTruncate.unwrap())(file, length) }
}

unsafe extern "C" fn sync(file: File, flags: c_int) -> c_int {
    let j = unsafe { journal(file) };
    let status = j.span.flush(&mut sink(file, j.original));
    if status != SQLITE_OK {
        return status;
    }
    unsafe { ((*j.original).xSync.unwrap())(file, flags) }
}

unsafe extern "C" fn close(file: File) -> c_int {
    // Restore the original dispatch table before delegating destruction.
    let mut j = unsafe { Box::from_raw((*file).pMethods.cast_mut().cast::<Journal>()) };
    unsafe { (*file).pMethods = j.original };
    let status = j.span.flush(&mut sink(file, j.original));
    let result = unsafe { ((*j.original).xClose.unwrap())(file) };
    if status == SQLITE_OK { result } else { status }
}

#[cfg(all(test, not(target_arch = "wasm32")))]
mod tests {
    use super::*;

    #[test]
    fn failed_batch_never_reaches_commit_or_retries() {
        let mut span = Span::new(4096);
        let mut invalid = |_: i64, _: &[u8]| panic!("non-commit frame should be buffered");
        assert_eq!(span.put(32, &[0; 24], invalid), SQLITE_OK);
        assert_eq!(span.put(56, &[9; 4096], invalid), SQLITE_OK);
        assert_eq!(span.get(56, 4096).unwrap()[0], 9);
        let mut commit = [0; 24];
        commit[7] = 1;
        assert_eq!(
            span.put(4152, &commit, |at, data| {
                assert_eq!((at, data.len()), (32, 4120));
                SQLITE_FULL
            }),
            SQLITE_FULL
        );
        assert_eq!(span.flush(&mut invalid), SQLITE_OK);
        assert_eq!(span.get(56, 4096), None);
    }

    #[test]
    fn sequential_frames_coalesce_and_a_rewind_invalidates_cached_reads() {
        let mut span = Span::new(4096);
        let mut writes = Vec::new();
        let mut send = |at: i64, data: &[u8]| {
            writes.push((at, data.len()));
            SQLITE_OK
        };
        for i in 0..50 {
            assert_eq!(span.put(32 + i * 4120, &[0; 24], &mut send), SQLITE_OK);
            assert_eq!(
                span.put(56 + i * 4120, &[i as u8; 4096], &mut send),
                SQLITE_OK
            );
        }
        let mut marker = [0; 24];
        marker[7] = 3;
        let end = 32 + 50 * 4120;
        assert_eq!(span.put(end, &marker, &mut send), SQLITE_OK);
        assert_eq!(span.put(end + 24, &[1; 4096], &mut send), SQLITE_OK);
        assert!(writes.len() < 10);
        assert!(writes.iter().all(|(_, count)| *count <= WRITE_LIMIT));
        assert_eq!(writes.last(), Some(&(end + 24, 4096)));
        assert_eq!(writes[writes.len() - 2], (end, 24));
        assert_eq!(
            writes.iter().map(|(_, count)| count).sum::<usize>(),
            51 * 4120
        );
        assert_eq!(span.get(56 + 49 * 4120, 4096).unwrap()[5], 49);
        assert_eq!(span.put(0, &[1; 32], |_, _| SQLITE_OK), SQLITE_OK);
        assert_eq!(span.get(56, 4096), None);
    }

    #[test]
    fn stock_sqlcipher_recovers_uncheckpointed_log_and_ignores_rollback() {
        let base = std::env::temp_dir().join(format!("chat-wal-{}", std::process::id()));
        let crash = base.with_extension("copy");
        let wal = |path: &std::path::Path| format!("{}-wal", path.display());
        let open = |name: &std::path::Path| {
            let db = Connection::open(name).unwrap();
            crate::rt::db_key(&db, &[8; 32]).unwrap();
            db.execute_batch("PRAGMA locking_mode=EXCLUSIVE; PRAGMA journal_mode=WAL; PRAGMA cache_size=12; PRAGMA wal_autocheckpoint=0;").unwrap();
            db
        };
        let verify = |db: &Connection| {
            let n: i64 = db
                .query_row("SELECT count(*) FROM data WHERE length(v)=3000", [], |r| {
                    r.get(0)
                })
                .unwrap();
            assert_eq!(n, 1200);
            let check: String = db
                .query_row("PRAGMA integrity_check", [], |r| r.get(0))
                .unwrap();
            assert_eq!(check, "ok");
        };
        {
            let db = open(&base);
            assert!(install(&db).unwrap());
            assert!(!install(&db).unwrap());
            db.execute_batch(
                "CREATE TABLE data (id INTEGER PRIMARY KEY,v BLOB);
                PRAGMA synchronous=NORMAL; BEGIN;
                WITH RECURSIVE seq(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM seq WHERE n<1100)
                    INSERT INTO data SELECT n,randomblob(3000) FROM seq;
                COMMIT; PRAGMA synchronous=FULL;
                INSERT INTO data(v) SELECT v FROM data LIMIT 100;
                BEGIN; DELETE FROM data WHERE id % 2 = 0; ROLLBACK;",
            )
            .unwrap();
            std::fs::copy(&base, &crash).unwrap();
            std::fs::copy(wal(&base), wal(&crash)).unwrap();
            verify(&open(&crash));
            db.execute_batch("PRAGMA wal_checkpoint(TRUNCATE); UPDATE data SET v=randomblob(3000) WHERE id<=100;").unwrap();
            verify(&db);
        }
        verify(&open(&base));
        for path in [&base, &crash] {
            std::fs::remove_file(path).unwrap();
            let _ = std::fs::remove_file(wal(path));
        }
    }
}
