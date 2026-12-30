//! What this engine answers, asked for by name: the C core (core/) is held against it in core/tests, on many more inputs than anyone would write
//! down. Goes with this engine.

use std::panic::{AssertUnwindSafe, catch_unwind};
use std::rc::Rc;

use serde_json::Value;

use crate::room::Emote;
use crate::rows::{self, Cells, Listed, Shown};

#[derive(PartialEq)]
struct Line(String, Option<i64>);
impl Shown for Line {
    const COLUMNS: usize = 3;
    fn put(&self, row: &mut Cells) {
        row.text(&self.0);
        row.number(self.1.map(|n| n as u64));
        row.list(&vec![Emote(self.0.clone(), "é".into()); self.1.unwrap_or(0) as usize % 3]);
    }
}
impl Listed for Line {
    fn id(&self) -> &str {
        &self.0
    }
}

/// JSON in, bytes out. Nothing when it broke.
fn answer(name: &str, arg: &str) -> Option<Vec<u8>> {
    let json = |v: Value| Some(v.to_string().into_bytes());
    let a: Value = serde_json::from_str(arg).ok()?;
    match name {
        "render" => Some(crate::markdown::render(a.as_str()?).into_bytes()),
        "message" => json(crate::markdown::of_message(&a)),
        "diff" => {
            let of = |k: &str| a[k].as_array().unwrap().iter().map(|l| Rc::new(Line(l[0].as_str().unwrap().into(), l[1].as_i64()))).collect::<Vec<_>>();
            Some(rows::encode(rows::change(&of("old"), &of("new"), false).into_iter().collect(), false, false))
        }
        _ => None,
    }
}

/// `out` gets the answer, to be given back to `oracle_free`. False when Rust broke on it.
///
/// # Safety
/// The texts are UTF-8 and so long.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn oracle(name: *const u8, name_len: usize, arg: *const u8, arg_len: usize, out: *mut *mut u8, out_len: *mut usize) -> bool {
    // SAFETY: as above.
    let (name, arg) = unsafe { (std::slice::from_raw_parts(name, name_len), std::slice::from_raw_parts(arg, arg_len)) };
    let (Ok(name), Ok(arg)) = (std::str::from_utf8(name), std::str::from_utf8(arg)) else { return false };
    static QUIET: std::sync::Once = std::sync::Once::new();
    QUIET.call_once(|| std::panic::set_hook(Box::new(|_| ())));
    let Ok(Some(bytes)) = catch_unwind(AssertUnwindSafe(|| answer(name, arg))) else { return false };
    let bytes = Box::leak(bytes.into_boxed_slice());
    // SAFETY: C's own.
    unsafe {
        *out_len = bytes.len();
        *out = bytes.as_mut_ptr();
    }
    true
}

/// # Safety
/// From `oracle`, once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn oracle_free(at: *mut u8, len: usize) {
    drop(unsafe { Box::from_raw(std::ptr::slice_from_raw_parts_mut(at, len)) });
}
