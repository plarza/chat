//! Media into a file as it arrives, for a video that plays before all of it is here. One thread decrypts and writes; the engine's own
//! only passes on what the network brings, no more than a few pieces ahead. Never all of it in memory.

use std::cell::Cell;
use std::fs::File;
use std::io::{Error as IoError, ErrorKind, Read, Write};
use std::path::{Path, PathBuf};

use matrix_sdk_crypto::{AttachmentDecryptor, MediaEncryptionInfo};
use serde_json::{Value, json};
use tokio::sync::mpsc::{Receiver, UnboundedSender, channel, unbounded_channel};

use crate::client::Client;
use crate::error::{Error, Result};
use crate::{media, rt};

/// Pieces on their way from the network to the disk.
const AHEAD: usize = 16;
/// Tried again so often without anything new.
const TRIES: u32 = 4;

enum Piece {
    Bytes(bytes::Bytes),
    /// All of it came: without this it was broken off.
    End,
}

/// The pieces as one file to read.
struct Pieces {
    from: Receiver<Piece>,
    now: bytes::Bytes,
    ended: bool,
}

impl Read for Pieces {
    fn read(&mut self, out: &mut [u8]) -> std::io::Result<usize> {
        while self.now.is_empty() && !self.ended {
            match self.from.blocking_recv() {
                Some(Piece::Bytes(b)) => self.now = b,
                Some(Piece::End) => self.ended = true,
                None => return Err(ErrorKind::UnexpectedEof.into()),
            }
        }
        let n = self.now.len().min(out.len());
        out[..n].copy_from_slice(&self.now.split_to(n));
        Ok(n)
    }
}

fn wrong(e: IoError) -> Error {
    match e.kind() {
        ErrorKind::StorageFull | ErrorKind::QuotaExceeded => Error::Full,
        // The decryptor's only words of its own: the hash at the end.
        ErrorKind::Other => Error::Crypto("The file isn't what was sent".into()),
        _ => Error::Store(e.to_string()),
    }
}

/// Writes until the end, and says after each piece how much there is.
fn write(mut file: File, mut from: impl Read, told: &UnboundedSender<u64>) -> std::io::Result<()> {
    let mut piece = vec![0; 64 * 1024];
    let mut all = 0;
    loop {
        let n = from.read(&mut piece)?;
        if n == 0 {
            return Ok(());
        }
        file.write_all(&piece[..n]).map_err(|e| if e.kind() == ErrorKind::Other { ErrorKind::BrokenPipe.into() } else { e })?;
        all += n as u64;
        let _ = told.send(all);
    }
}

/// Takes the file away again, unless all went well: also when whoever waited gave up.
struct Unfinished(Option<PathBuf>);

impl Drop for Unfinished {
    fn drop(&mut self) {
        if let Some(p) = self.0.take() {
            let _ = std::fs::remove_file(p);
        }
    }
}

/// `got`: how many bytes can be read from the file, and of how many (0: not known).
pub async fn into_file(c: &Client, source: &str, path: &str, got: impl Fn(u64, u64)) -> Result<()> {
    let src: Value = serde_json::from_str(source).unwrap_or_else(|_| json!({ "url": source }));
    let file = File::create(path).map_err(wrong)?;
    let mut unfinished = Unfinished(Some(Path::new(path).to_owned()));

    // Here already: being sent, or seen before.
    let here = if src.get("local").is_some() {
        Some(media::load(c, source, None, false).await?.0)
    } else {
        c.store.media(&media::kept_as(source, None)).await.ok().flatten().map(|m| m.0.into())
    };
    if let Some(bytes) = here {
        let length = bytes.len() as u64;
        let mut file = file;
        tokio::task::spawn_blocking(move || file.write_all(&bytes)).await.map_err(|_| Error::Cancelled)?.map_err(wrong)?;
        unfinished.0 = None;
        got(length, length);
        return Ok(());
    }

    let (url, info) = match src.get("file") {
        Some(file) => (file["url"].as_str(), Some(serde_json::from_value::<MediaEncryptionInfo>(media::keys_of(file)).map_err(|e| Error::invalid(format!("Bad file keys: {e}")))?)),
        None => (src["url"].as_str(), None),
    };
    let from = media::path_of(url.ok_or_else(|| Error::invalid("No media there"))?, None)?;

    let (tx, rx) = channel(AHEAD);
    let (told, mut said) = unbounded_channel();
    let writes = tokio::task::spawn_blocking(move || {
        let mut pieces = Pieces { from: rx, now: bytes::Bytes::new(), ended: false };
        match info {
            None => write(file, pieces, &told).map_err(wrong),
            Some(info) => {
                let clear = AttachmentDecryptor::new(&mut pieces, info).map_err(|e| Error::Crypto(e.to_string()))?;
                write(file, clear, &told).map_err(wrong)
            }
        }
    });

    let length = Cell::new(0);
    let fetches = async {
        let tx = tx;
        let (mut so_far, mut tries) = (0u64, 0);
        loop {
            let broke = match c.api.arriving(&from, so_far).await {
                Ok(mut answer) => {
                    // A server that starts over sends again what is here.
                    let mut skip = if answer.status == 206 { 0 } else { so_far };
                    if let Some(n) = answer.length() {
                        length.set(n + if answer.status == 206 { so_far } else { 0 });
                    }
                    loop {
                        match answer.piece().await {
                            Ok(Some(mut b)) => {
                                let over = skip.min(b.len() as u64);
                                let _ = b.split_to(over as usize);
                                skip -= over;
                                if b.is_empty() {
                                    continue;
                                }
                                so_far += b.len() as u64;
                                tries = 0;
                                if tx.send(Piece::Bytes(b)).await.is_err() {
                                    // The writer gave up, and says why.
                                    return Ok(());
                                }
                            }
                            Ok(None) => {
                                let _ = tx.send(Piece::End).await;
                                return Ok(());
                            }
                            Err(e) => break Error::Network(e),
                        }
                    }
                }
                Err(e) => e,
            };
            tries += 1;
            if tries == TRIES || !(matches!(broke, Error::Network(_)) || matches!(broke.status(), Some(502..=504))) {
                return Err(broke);
            }
            rt::sleep(256 << tries).await;
        }
    };
    let tells = async {
        while let Some(n) = said.recv().await {
            got(n, length.get().max(if length.get() > 0 { n } else { 0 }));
        }
    };
    let (fetched, ()) = futures_util::join!(fetches, tells);
    let written = writes.await.map_err(|_| Error::Store("The file couldn't be written".into()))?;
    fetched?;
    written?;
    unfinished.0 = None;
    Ok(())
}
