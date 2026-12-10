<p align="center"><img src="docs/icon.png" width="112" height="112" alt="Chat"></p>

<h1 align="center">Chat</h1>

<p align="center">A Matrix client for the web and iPhone.</p>

<p align="center"><img src="docs/showcase.webp" alt="Chat in a browser, and on iPhone: the chat list and a conversation"></p>

## Features

- Spaces, DMs, threads, replies, reactions, edits, pins, mentions, read receipts and typing
- End-to-end encryption, with verification by emoji or QR code and a recovery key
- Voice and video calls through Element Call
- Light and dark themes based on vim and VS Code themes, with custom accent and bubble colours
- Messages in bubbles or rows
- Every chat's whole history on the device, and instant search across all of it, encrypted chats
  too
- Everything you do shows at once: sent, reacted, edited, deleted, renamed, moved
- Sign-in with OAuth, or with a password on servers that don't offer OAuth

## Running it

Chat needs a homeserver with simplified sliding sync (MSC4186), such as Synapse or Tuwunel.

```sh
bun install
bun run dev                 # http://localhost:5280
VITE_DEMO=1 bun run dev     # made-up data, no account needed
bun run build               # a static site in build/
bun run compress            # .br and .gz copies, for servers that serve them
```

`VITE_HOMESERVER` sets the server suggested at sign-in. Serve `build/` with every route falling
back to `index.html`. Files under `_app/immutable/` never change and can be cached forever.

`push/gateway.ts` is the iPhone app's push gateway (the Matrix Push Gateway API, in front of
Apple's): `nix build .#push`, with `APNS_KEY_FILE`, `APNS_KEY_ID` and `APNS_TEAM_ID` set. Pushers
ask for event ids only, so no message passes through it.

`bun test tests/` runs the end-to-end tests in Chrome (or Playwright's Chromium), after
`cd bench && bun install`: most against the demo, and `tests/session.test.ts` against a homeserver
it starts: matrix.aza.network's own vmhs, run on azalab-1 (`tests/homeserver.ts`, and `vmhs-test`
in aza/homelab).

`bench/` measures the production build against a real homeserver over a simulated slow link
(see [`bench/README.md`](bench/README.md)). The iPhone app is in [`ios/`](ios/README.md).

## Architecture

- The web app's Matrix engine is our own, in Rust (`sdk/`), compiled to WebAssembly. It sends the
  UI plain snapshots and diffs (`src/lib/protocol.ts`): the room list and every open timeline are
  worked out in the engine, and only their changes cross to the tabs. Every version of a timeline's
  list has a number, and a diff goes from one to the next: a subscriber applies it only to the
  version it was made from, and otherwise asks for the whole list again, so no copy is ever a list
  made by applying changes to the wrong one.
- The engine runs in one tab's dedicated worker (its store needs OPFS's sync access handles,
  which only a dedicated worker has): the tab holding the engine lock, which every tab waits for
  in turn, and which keeps the browser from freezing that tab. A SharedWorker
  (`src/lib/worker/broker.ts`) gives every tab a MessagePort to it, and new ones when another tab
  takes it over (the one running it closed, or its engine broke).
- The store is SQLite, the whole file encrypted (SQLCipher), on OPFS in the browser and a file on
  iPhone: the same Rust on both (`store.rs`). Events are compressed with zstd and a dictionary
  trained on the account's own; with the search index, an event takes about 300 bytes.
- Sync is simplified sliding sync (MSC4186) only: one long-poll at a time, each response applied
  whole, its rooms, events and position committed in one transaction. The store is the cache: a
  start shows the last list at once.
- A room's history is stored as chunks (`timeline/chunks.rs`): runs of events the server gave
  without a hole, oldest first. A sync that skips ahead starts a new chunk; fetching back from it
  joins it to the one before as soon as a page reaches any event that one has. Each chunk numbers
  its events in a range of its own, so an event's place never changes, and a room shows its newest
  chunk and those joined to it, never a run on the far side of a hole.
- Every chat's whole history is read into the store in the background (`history.rs`), newest
  chats first and a chat being searched before any, resumable after a reload or relaunch.
- Search is FTS5 (trigram: any part of a word, any script, accents and case aside) over every
  message stored, newest first: rows are numbered by time, so the index stops at a page. A chat
  of ordinary size is searched by reading its messages newest first.
- End-to-end encryption is matrix-sdk-crypto's OlmMachine with its IndexedDB store (the one
  Element Web runs on). Late room keys decrypt exactly the events that waited for them, wherever
  they're stored; keys missing from this device come from the key backup as history is read.
- Changes you make are made locally first and sent after (`optimistic.rs`, and the send queue):
  put back only if the server refuses.
- Timelines are reference-counted across tabs: the first subscriber opens one, and the last one
  closes it.
- Where SharedWorker isn't available (Chrome on Android), only the tab holding the engine lock
  has Chat.
- The engine holds a Web Lock on the store, since two clients on one store corrupt it. After a
  deploy, the new version's engine waits for it and has the old version's tabs reload.
- The engine fetches and decrypts media, which the UI keeps as blob URLs in an LRU cache.
- Calls are Element Call in an iframe, answered over the widget API by `src/lib/worker/calls.ts`.
- The iPhone app is SwiftUI over the same engine, built natively (`cargo xtask ios`) and called
  through its Swift bindings.
- `sdk/` is the engine, `src/lib/worker/` hosts it, `src/lib/client/` holds the UI's state, and
  `src/lib/components/` holds the UI. In `sdk/src/`:
  - `lib.rs`: sign-in, opening an account, and its calls; `web.rs` exports them to the worker
    (wasm-bindgen) and `ffi.rs` to Swift (uniffi).
  - `sync.rs`, `store.rs`, `api.rs`, `auth.rs`: sync, storage and HTTP.
  - `rt/`: where it runs. `web.rs` is the browser (fetch, SQLite on OPFS); `native.rs` is the
    iPhone (one engine thread on tokio, reqwest, SQLite off it).
  - `markdown.rs`: a message's Markdown as Matrix content.
  - `room/`: the room list, members, spaces and push rules.
  - `timeline/`: items and their diffs, pagination, relations and the send queue.
  - `crypto/`: the OlmMachine, verification, and recovery and key backup.
  - `media.rs`, `search.rs`, `history.rs`: media, message search on this device, and reading
    every chat's history in.
  - `ops/`: every request of the UI, by area, and the topics it subscribes to.

## Building the engine

`sdk/xtask` builds it. wasm-bindgen and uniffi run inside it as libraries, at the versions
Cargo.lock pins, so there's no command-line tool to install or keep in step.

- `cargo xtask web` (or `bun run sdk`), in `sdk/`: the browser's build and its bindings, committed
  (`src/lib/engine/`) so building the site needs only Bun. Needs the `wasm32-unknown-unknown`
  target, and binaryen's wasm-opt for the release build: under 3 minutes cold. SQLCipher is
  compiled to wasm with the system's clang, and archived with the Rust toolchain's `llvm-ar`
  (fetched into `target/` when `llvm-tools` isn't installed).
- `cargo xtask ios`: the iPhone's and the simulator's, built together, with their Swift bindings,
  as the Swift package `ios/build/ChatEngine`.
- `--dev` on either is a quicker, unoptimized build.
- `bun test tests/engine.test.ts` runs the native engine end to end against the test homeserver.
