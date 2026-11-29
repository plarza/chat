# Chat for iPhone

The iPhone app: SwiftUI over matrix-rust-sdk's Swift bindings, with the web app's design.

## Features

- Sign in with OAuth (or a password, where that's all the server has); stays signed in from the Keychain.
- Every chat, latest first, with unread counts; spaces across the top, tapped again to leave.
- Messages in bubbles: replies, reactions, threads, edits, deletes, photos, files, typing.
- Read receipts, mark as read, notification levels per chat, leave.
- Every theme the web app has, with the theme's own colours for the accent and bubbles.
- Unlock encrypted history with the recovery key.

## How it works

matrix-rust-sdk's prebuilt Swift bindings (`MatrixRustSDK`) do the sync, encryption and storage
(SQLite, encrypted with a passphrase kept in the Keychain), the same Rust core the web app runs as
wasm. Its listeners feed plain Swift values, converted where they arrive, to `@Observable` models
on the main actor in order (`Matrix/`); SwiftUI draws them (`UI/`). The themes are generated from
the web app's CSS by `scripts/themes.py`, so both stay the same.

## Develop

| Task | Command |
|---|---|
| Build and install on a simulator | `scripts/sim.sh` (`SIM=<udid>`) |
| Themes after changing the web app's | `scripts/themes.py` |
| TestFlight | `scripts/testflight.sh [build]` |

The SDK's simulator library is Apple silicon only: build simulators with `ARCHS=arm64`.
