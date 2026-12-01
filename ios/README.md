# Chat for iPhone

The iPhone app: SwiftUI over matrix-rust-sdk's Swift bindings, with the web app's design.

## Features

- Sign in with OAuth (or a password, where that's all the server has); stays signed in from the Keychain.
- Every chat, latest first, with unread counts and drafts; spaces across the top, tapped again to leave,
  and dragged to reorder (the order follows you to the web). Invites to spaces are with the chats'.
  Swipe a chat right to mark it read or unread, left to mute it; touch and hold it to pin it, keep it low
  priority or change its notifications. Search on the keyboard opens the top
  match; a search that finds nothing in a space offers every chat.
- Messages in bubbles or rows: replies, reactions, threads, edits, deletes, photos, files, link
  previews, typing, read receipts and pinned messages. Pin or unpin from a message's menu (where your
  power level allows); pinned messages show as themselves, photos and videos included. Touch and hold a
  reaction to see who reacted, or a photo or video to save it to Photos or copy it. Three or more room changes in a
  row fold into one line, as on the web. A conversation's header says when they're online or away.
- Attach photos or files from the composer's +, or share them to Chat or a chat it suggests in the
  share sheet: they join the message you're writing, and go out with its text as one. Emoji, custom
  emoji and stickers are in the picker on the composer's right. Files and audio open in Quick Look.
- Swipe a message to reply (left or right, as set), double-tap it for your quick reaction, and swipe
  right anywhere to go back.
- Deleting a message, leaving a chat, ignoring someone, making someone an admin and opening a chat to
  anyone all ask first.
- Text follows the system's text size (Dynamic Type, capped where layouts hold); Reduce Motion stills
  the looping animations; VoiceOver hears who sent each message and when.
- Photos and videos full screen: pinch or double-tap to zoom, swipe between them, drag down to close.
- The web app's settings: profile (picture, banner, name colour), notification rules and keywords,
  emoji packs, appearance, verification with another device, recovery, privacy, ignored people,
  sessions, and a chat's name, topic, picture, access and roles.

- Notifications when the app is closed: the push names the event, and the notification extension
  (`Notifications/`) fetches and decrypts it from the app's store, so the sender and message show.
  Tap one to open the chat.

## How it works

matrix-rust-sdk's prebuilt Swift bindings (`MatrixRustSDK`) do the sync, encryption and storage
(SQLite, encrypted with a passphrase kept in the Keychain), the same Rust core the web app runs as
wasm. Its listeners feed plain Swift values, converted where they arrive, to `@Observable` models
on the main actor in order (`Matrix/`); SwiftUI draws them (`UI/`). The themes are generated from
the web app's CSS by `scripts/themes.py`, so both stay the same.

The share extension (`Share/`) leaves what's shared in the app group and opens the app, which adds it
to the message (`AppModel.takeShared`). iOS suggests the chats you send to (`Matrix/Suggestions.swift`).

The store is in the app group, shared with the notification extension, and iOS kills an app that's
suspended holding a lock there (`0xdead10cc`). So in the background the app sends what's on its way
out, stops the sync and closes the store (`Session.setForeground`), and the extension closes it
before it answers. Anything that can run as the app comes back waits for `Session.awake()`.

## Develop

| Task | Command |
|---|---|
| Build and install on a simulator | `scripts/sim.sh` (`SIM=<udid>`) |
| Themes after changing the web app's | `scripts/themes.py` |
| Icons (Lucide) after using a new one | `scripts/lucide.py` |
| TestFlight | `scripts/testflight.sh [build]` |

The SDK's simulator library is Apple silicon only: build simulators with `ARCHS=arm64`.
