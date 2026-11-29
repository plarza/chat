<p align="center"><img src="docs/icon.png" width="112" height="112" alt="Chat"></p>

<h1 align="center">Chat</h1>

<p align="center">A Matrix client for the web and iPhone, built on matrix-rust-sdk.</p>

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

`bench/` measures the production build against a real homeserver over a simulated slow link
(see [`bench/README.md`](bench/README.md)). The iPhone app is in [`ios/`](ios/README.md).

## Architecture

```
tab ─┐                         SharedWorker (one per origin)
tab ─┼─ MessagePort ──────────▶ hub.ts: requests + topics
tab ─┘  plain data only          └─ matrix-rust-sdk (wasm): Client, SyncService,
                                    RoomListService, Timeline, Encryption, WidgetDriver
                                    └─ IndexedDB (state, crypto, event cache, media)
```

- matrix-rust-sdk runs as WebAssembly in a SharedWorker, which every tab shares. The worker owns
  every SDK object and sends the UI plain snapshots and diffs (`src/lib/protocol.ts`).
- Timelines are reference-counted across tabs: the first subscriber opens one, and the last one
  closes it.
- Where SharedWorker isn't available (Chrome on Android), the tab holding a Web Lock runs the
  client in a dedicated worker.
- The SDK fetches and decrypts media, which the UI keeps as blob URLs in an LRU cache.
- The iPhone app is SwiftUI over the SDK's Swift bindings.
- `src/lib/worker/` hosts the SDK, `src/lib/client/` holds the UI's state, and
  `src/lib/components/` holds the UI.

## Building the SDK

The wasm build and its bindings are committed, so building the app needs only Bun. Run
`bun run sdk` to bump or patch matrix-rust-sdk. It builds `bindings/matrix-sdk-ffi` for
`wasm32-unknown-unknown`, with the patches in `sdk/patches/`:

- uniffi-bindgen-react-native, ported to uniffi 0.32
- QR code device verification in the FFI
- wasm builds of the FFI exports that otherwise exist only on native platforms

A cold build takes about 25 minutes, and a rebuild about 3.

## Screenshots

The people and conversations in the screenshots are made up (`src/lib/demo/data.ts`). The
browser shot is the demo build, and the iPhone shots come from a homeserver seeded with the
same data by `bench/showcase.ts`. `docs/showcase.html` lays them out, and
`bench/render-showcase.ts` renders it.
