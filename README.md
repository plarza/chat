<p align="center"><img src="docs/icon.png" width="112" height="112" alt="Chat"></p>

<h1 align="center">Chat</h1>

<p align="center">A Matrix client for the web and iPhone.</p>

<p align="center"><img src="docs/showcase.webp" alt="The chat list and a conversation on web and iPhone"></p>

Open a chat, read its latest messages or search back to the first one. Chat keeps an encrypted
copy on each device. Search works offline for messages the device has already read and decrypted.

## Run the web app

Install Bun 1.5 and Node.js 26. SvelteKit uses Node to talk to TypeScript 7.

```sh
bun install
VITE_DEMO=1 bun run dev    # sample chats, no account
bun run dev                # http://localhost:5280
bun run build              # static site in build/
bun run compress           # optional .br and .gz files
```

For a real account, use a homeserver with simplified sliding sync (MSC4186).
`VITE_HOMESERVER` sets the server suggested at sign-in. Serve unknown routes from
`index.html` and cache `_app/immutable/` indefinitely.

## How a message gets to the screen

1. **Send.** Chat shows a pending message immediately. Each chat sends in order. The engine
   saves the server's copy and removes the pending send in the same transaction. Attachments
   up to 128 MiB can resume after a restart.
2. **Read.** The server gives Chat ordered runs of events. A backward page token marks a gap.
   Scrolling and background history use the same code to fill it. The message ID identifies a
   repeat, even when several messages say “ok” at the same time.
3. **Search.** The encrypted SQLite store indexes the current text of each message. While
   older messages are arriving, a new match can land between two results already on screen.
   Chat rechecks those results until history is complete, then continues from the exact last row.
4. **Display.** A view shows a room, a thread, pins or the messages around a selected result.
   The engine numbers each version. A client missing a change asks for a fresh snapshot.

### Web attachments

Each conversation queues submissions before preparing files. A video starts processing on Send.
H.264 MP4 with AAC or no audio passes through unchanged. A dedicated worker remuxes compatible
tracks and uses WebCodecs for other formats when available. Chat checks for a readable frame
before switching to the converted file. If conversion fails or would lose the primary audio
track, it sends the original. Choose **Original file** in attachment details to skip conversion.

The player owns its object URL while open, so cache eviction cannot interrupt a seek.
Uploads update one local timeline row per view. The browser tests cover playback beyond the
96 MiB cache, decoding failures and a Matrix upload followed immediately by another message.

### Engine

Both apps use [the Rust engine](sdk/src/). On the web, [one worker](src/lib/worker/) owns
the store. A SharedWorker connects tabs to the dedicated worker that holds the store lock where available. Each tab keeps one list per
open view and passes it to [Svelte](src/lib/components/). The [iPhone app](ios/README.md)
uses the same engine through Swift bindings. Calls use Element Call.

The [engine and client rebuild study](bench/overnight.md) covers interaction latency, memory, search and recovery tests. The [first study](bench/rebuild.md) records the earlier performance refactor.

## Build and test

The web bindings in `src/lib/engine/` are checked in. Rebuild after changing Rust.

```sh
(cd sdk && cargo xtask web)            # or bun run sdk
(cd sdk && cargo xtask ios --dev)      # Swift package and Xcode project
(cd sdk && cargo test --lib)
(cd bench && bun install)
bun run check
bun run test
```

The web build needs the Rust `wasm32-unknown-unknown` target, clang and LLVM's `ar`.
The build tool can fetch `llvm-tools` and uses Binaryen's `wasm-opt` for release builds
when installed. Pass `--dev` to either engine build for development.

The [tests](tests/) use Chrome or Playwright Chromium. Server tests start isolated vmhs
instances on `azalab-1` over SSH. See [test setup](tests/homeserver.ts) for local options
and [benchmarks](bench/README.md) for measurements on a slow connection.
