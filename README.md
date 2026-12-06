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

`bun test tests/tour.test.ts` is the tour: every screen of both apps in every state, on a seeded
vmhs, with layout and accessibility checks, and screenshots for `bun tests/tour/critic.ts`
to review. `tests/.tour/index.html` shows them all. See [`AGENTS.md`](AGENTS.md).

`bench/` measures the production build against a real homeserver over a simulated slow link
(see [`bench/README.md`](bench/README.md)). The iPhone app is in [`ios/`](ios/README.md).

## Architecture

- The web app's Matrix engine is our own, in Rust (`sdk/`), compiled to WebAssembly. It runs in a
  SharedWorker, which every tab shares, and sends the UI plain snapshots and diffs
  (`src/lib/protocol.ts`): the room list and every open timeline are worked out in the engine,
  and only their changes cross to the tabs.
- Sync is simplified sliding sync (MSC4186) only: one long-poll at a time, each response applied
  whole, its rooms, events and position committed to IndexedDB in one transaction (values
  encrypted, XChaCha20-Poly1305). The store is the cache: a start shows the last list at once.
- End-to-end encryption is matrix-sdk-crypto's OlmMachine with its IndexedDB store (the one
  Element Web runs on). Late room keys decrypt exactly the events that waited for them; keys
  missing from this device are fetched from the key backup.
- Timelines are reference-counted across tabs: the first subscriber opens one, and the last one
  closes it.
- Where SharedWorker isn't available (Chrome on Android), the tab holding a Web Lock runs the
  client in a dedicated worker.
- The worker holds a Web Lock on the store, since two clients on one store corrupt it. After a
  deploy, the new version's worker waits for it and has the old version's tabs reload.
- The engine fetches and decrypts media, which the UI keeps as blob URLs in an LRU cache.
- Calls are Element Call in an iframe, answered over the widget API by `src/lib/worker/calls.ts`.
- The iPhone app is SwiftUI over matrix-rust-sdk's Swift bindings.
- `sdk/` is the engine, `src/lib/worker/` hosts it, `src/lib/client/` holds the UI's state, and
  `src/lib/components/` holds the UI. In `sdk/src/`:
  - `lib.rs`: sign-in, opening an account, and its calls; `web.rs` exports them to the worker
    (wasm-bindgen) and `ffi.rs` to Swift (uniffi).
  - `sync.rs`, `store.rs`, `api.rs`, `auth.rs`: sync, storage and HTTP.
  - `rt/`: where it runs. `web.rs` is the browser (fetch, IndexedDB); `native.rs` is the iPhone
    (one engine thread on tokio, reqwest, SQLite).
  - `markdown.rs`: a message's Markdown as Matrix content.
  - `room/`: the room list, members, spaces and push rules.
  - `timeline/`: items and their diffs, pagination, relations and the send queue.
  - `crypto/`: the OlmMachine, verification, and recovery and key backup.
  - `media.rs`, `search.rs`: media, and message search on this device.
  - `ops/`: every request of the UI, by area, and the topics it subscribes to.

## Building the engine

`sdk/xtask` builds it. wasm-bindgen and uniffi run inside it as libraries, at the versions
Cargo.lock pins, so there's no command-line tool to install or keep in step.

- `cargo xtask web` (or `bun run sdk`), in `sdk/`: the browser's build and its bindings, committed
  (`src/lib/engine/`) so building the site needs only Bun. Needs the `wasm32-unknown-unknown`
  target, and binaryen's wasm-opt for the release build: under 3 minutes cold.
- `cargo xtask ios`: the iPhone's and the simulator's, built together, with their Swift bindings,
  as the Swift package `ios/build/ChatEngine`.
- `--dev` on either is a quicker, unoptimized build.
- `bun test tests/engine.test.ts` runs the native engine end to end against the test homeserver.
