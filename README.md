<p align="center"><img src="docs/icon.png" width="112" height="112" alt="Chat"></p>

<h1 align="center">Chat</h1>

<p align="center"><b>Matrix chat that never makes you wait.</b><br>
Rooms open the moment you tap them, and history scrolls at full frame rate.</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/desktop-dark.png">
    <img src="docs/desktop-light.png" alt="Chat in a browser: spaces, rooms, a conversation and its members">
  </picture>
</p>

<p align="center">
  <img src="docs/ios-chats.png" width="300" alt="Chat on iPhone: the chat list">
  &nbsp;&nbsp;
  <img src="docs/ios-general.png" width="300" alt="Chat on iPhone: a conversation with a picture">
</p>

## Why it's fast

- **The heavy lifting is off the main thread.** On the web, [matrix-rust-sdk](https://github.com/matrix-org/matrix-rust-sdk)
  runs as WebAssembly in a SharedWorker. Sync, encryption and storage happen there. The page only
  draws the diffs it's sent, and every tab shares the same client.
- **The iPhone app is native.** It uses SwiftUI over the same Rust core, with no web view.
- **Simplified sliding sync only.** The room list comes back in one request, whatever the
  account's size, and rooms load history only when you open them.
- **Measured on every change.** `bench/` drives the production build against a real homeserver
  over a slow, distant link. It times sign-in, switching rooms, scrolling and typing.

## Features

- Spaces, DMs, threads, replies, reactions, edits, pins, mentions, read receipts and typing
- End-to-end encryption, verification by emoji or QR code, and a recovery key
- Voice and video calls through Element Call
- Themes based on popular vim and VS Code themes, light and dark, with your own accent and bubble colours
- Messages in bubbles or rows
- Sign-in with OAuth, or a password where that's all the server offers

## Use it

It needs a homeserver with simplified sliding sync (MSC4186). Synapse and Tuwunel both support it.

```sh
bun install
bun run dev                 # http://localhost:5280
VITE_DEMO=1 bun run dev     # made-up data, no account needed
bun run build               # a static site in build/
bun run compress            # .br and .gz copies, for servers that serve them
```

`VITE_HOMESERVER` sets the server the sign-in screen suggests. Every route falls back to
`index.html`, and `_app/immutable/` can be cached forever.

The iPhone app is in [`ios/`](ios/README.md).

## How it fits together

```
tab ─┐                         SharedWorker (one per origin)
tab ─┼─ MessagePort ──────────▶ hub.ts: requests + topics
tab ─┘  plain data only          └─ matrix-rust-sdk (wasm): Client, SyncService,
                                    RoomListService, Timeline, Encryption, WidgetDriver
                                    └─ IndexedDB (state, crypto, event cache, media)
```

- The worker owns every SDK object and sends the UI plain snapshots and diffs
  (`src/lib/protocol.ts`). Timelines are reference-counted across tabs: the first subscriber
  opens one, and the last one closes it.
- Where SharedWorker is missing (Chrome on Android), the tab holding a Web Lock runs the client
  in a dedicated worker.
- Media comes through the SDK, which decrypts it, and is held as blob URLs in an LRU cache.
- `src/lib/worker/` hosts the SDK, `src/lib/client/` holds the UI's state, and
  `src/lib/components/` holds the UI.

## Building the SDK

The wasm build and its bindings are committed, so building the app needs only Bun. Run
`bun run sdk` only to bump or patch matrix-rust-sdk. It builds `bindings/matrix-sdk-ffi` for
`wasm32-unknown-unknown`, with the patches in `sdk/patches/`:

- uniffi-bindgen-react-native, ported to uniffi 0.32
- QR code device verification in the FFI
- wasm builds of the FFI exports that otherwise exist only on native platforms

A cold build takes about 25 minutes; a warm one takes about 3.

## Screenshots

The people and conversations in the screenshots are made up (`src/lib/demo/data.ts`). The
browser shots are the demo build. The iPhone shots come from a homeserver seeded with the same
data by `bench/showcase.ts`.
