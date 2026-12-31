<p align="center"><img src="docs/icon.png" width="112" height="112" alt="Chat"></p>

<h1 align="center">Chat</h1>

<p align="center">A Matrix client for the web and iPhone.</p>

<p align="center"><img src="docs/showcase.webp" alt="The chat list and a conversation on web and iPhone"></p>

On iPhone every screen is written in C and drawn by [aza's own engine](https://git.aza.network/aza/ui):
its glass, its springs, and nothing between a finger and what it moves. The web app is Svelte today;
[`web/`](web/) is the iPhone app itself in Chrome, at /new.html until it takes its place.

Open a chat, read its latest messages or search back to the first one. Chat keeps an encrypted
copy on each device. Search works offline for messages the device has already read and decrypted.

## Run the web app

Install Bun 1.5 and Node.js 26. SvelteKit uses Node to talk to TypeScript 7.

```sh
./deps.sh                  # our own libraries, at the commits in deps.lock
bun install
VITE_DEMO=1 bun run dev    # sample chats, no account
bun run dev                # http://localhost:5280
bun run build              # static site in build/
bun run compress           # optional .br and .gz files
```

For a real account, use a homeserver with simplified sliding sync (MSC4186).
`VITE_HOMESERVER` sets the server suggested at sign-in. Serve unknown routes from
`index.html` and cache `_app/immutable/` indefinitely. Pass `/_matrix/*` on the page's own
address to the homeserver too: Chat notices, checks that it's the account's own server, and goes
that way, so the browser stops asking leave (a CORS preflight) before each request.

## The iPhone app in Chrome

At [chat.aza.network/new.html](https://chat.aza.network/new.html), beside the app in `src/` until it takes its place. Whoever
is signed in on one is on the other.

```sh
web/make.sh                # needs Zig and Bun; prints the folder to serve
web/make.sh fake           # with the tests' made-up account and no engine
bun web/tests/real.ts      # two people on a throwaway homeserver, by mouse and keyboard, in half a minute
```

The screens in `ios/ui` and all they know in `ios/core`, compiled to WebAssembly (0.9 MB compressed) and drawn with WebGPU.
In a window with a mouse the chats stand on the left, the conversation beside them and its details on the right; pulled
narrow, it is the phone's layout.

| Keys | |
|---|---|
| ⌘K, ⌘⇧K | Search everything; a new chat |
| ⌥↓, ⌥↑ | The next chat and the one before |
| ⌘F, ⌘I | Search this chat; its details |
| ⌘, | Settings |
| Esc, the browser's Back, two fingers to the right | One step back |

What iOS does for the phone the page does here:

| | |
|---|---|
| `shim/` | The few headers of Apple's that the C includes, answered by Chrome: dates, languages, letters |
| `system.c`, `page.ts` | Threads that take turns. Each has a stack of its own, and C stops in the middle of a call until the page has answered (WebAssembly JSPI, so Chrome only) |
| `engine.c`, `engine.ts` | `core/include/chat_engine.h`, asked of the worker in `web/lib/worker`, which one tab runs for all |
| `files.c`, `files.ts`, `ogg.ts` | Photos, films, files, voice messages, notifications and signing in |
| `call.ts` | Element Call, over the conversation it is in |
| `host.c`, `host.js` | What else `ios/host` is on a phone: opening, copying, what is kept |

Not there yet: what a screen reader needs, and the old app's editor for emoji packs of a chat.

## How a message gets to the screen

1. **Send.** Chat shows a pending message immediately. Each chat sends in order. The engine
   saves the server's copy and removes the pending send in the same transaction. Attachments
   up to 128 MiB can resume after a restart. A photo goes as AVIF with a small JPEG and a BlurHash,
   encrypted like it, so a chat full of photos never decodes the originals.
2. **Read.** The server gives Chat ordered runs of events. A backward page token marks a gap.
   Scrolling and background history use the same code to fill it. The message ID identifies a
   repeat, even when several messages say “ok” at the same time.
3. **Search.** The encrypted store indexes the current text of each message, inside words too.
   While older messages are arriving, a new match can land between two results already on screen.
   Chat rechecks those results until history is complete, then continues from the exact last row.
4. **Display.** A view shows a room, a thread, pins or the messages around a selected result.
   Whoever watches one asks for what's new and gets the difference to what it was last given, as
   rows read in place. Between two looks nothing is worked out, so a busy chat gives one update for
   many messages and a hidden one costs nothing.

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

Both apps use [the Rust engine](sdk/src/): sync, sending, search and what the screens show are its
own; encryption is matrix-sdk-crypto's, with its own store of keys. Messages are in
[aza-store](sdk/src/store/) (SQLCipher), where opening a chat doesn't wait for history being
written. On the web one tab runs [the worker](web/lib/worker/) that holds the store, and the others
reach it; when that tab closes another takes over. The [iPhone app](ios/README.md) and its
notification extension share one copy of the engine. Calls use Element Call.

`sdk/src/store/old.rs` brings over the store of version 2. It goes in a later version.

The [engine and client rebuild study](bench/overnight.md) covers interaction latency, memory, search and recovery tests. The [first study](bench/rebuild.md) records the earlier performance refactor.

## Build and test

The web module in `web/lib/core/` is checked in. Rebuild after changing Rust.

```sh
(cd sdk && cargo xtask web)            # or bun run core
(cd sdk && cargo xtask apple)          # the iPhone app's framework, in ios/build
(cd sdk && cargo test --lib)
tests/remote.sh engine order keys      # the engine against a homeserver of its own, on azalab-1
(cd bench && bun install)
bun run check
bun run test
ios/tests/build.sh && ios/tests/all.sh # the iPhone app on this Mac, without a phone
ios/scripts/deploy.sh                  # onto the iPhone
```

A push to `main` releases the web app by itself.

The web build is aza-build's (`sdk/xtask`); `--dev` makes one for development. The
[push gateway](push/) is a crate of its own.

The [tests](tests/) use Chrome or Playwright Chromium. Server tests start isolated vmhs
instances on `azalab-1` over SSH. See [test setup](tests/homeserver.ts) for local options
and [benchmarks](bench/README.md) for measurements on a slow connection.
