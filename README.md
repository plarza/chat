<p align="center"><img src="docs/icon.png" width="112" height="112" alt="Chat"></p>

<h1 align="center">Chat</h1>

<p align="center">A Matrix client for the web and iPhone.</p>

<p align="center"><img src="docs/showcase.webp" alt="The chat list and a conversation on web and iPhone"></p>

All of it is C: the [engine](core/) that syncs, encrypts and keeps your chats, every [screen](ios/ui/), and
what draws them, [aza std](https://git.aza.network/aza/std), with its glass and its springs. The web app is the same
code in Chrome, not another app that looks like it.

Nothing in it is somebody else's library. The [database, compression, cryptography, TLS and HTTP/2](https://git.aza.network/aza/std)
are ours, and so is all that reads and writes photos, films and sound; decoding and encoding is the chip's or Chrome's. Only what
builds it comes from elsewhere: TypeScript, Bun and Nix, and FTLC, the compiler of the web's C.

Open a chat, read its latest messages or search back to the first one. Chat keeps an encrypted
copy on each device. Search works offline for messages the device has already read and decrypted.

## The web app

[chat.aza.network](https://chat.aza.network), in an up-to-date Chrome. The whole of it is 1.8 MB to fetch, its engine 0.4 of that.

```sh
bun install
bun run build              # the site in build/, for any server of files; its first run makes the C compiler
bun run compress           # .br and .gz beside each file
web/make.sh fake           # with the tests' made-up account and no engine; prints the folder to serve
bun web/tests/real.ts      # two people on a throwaway homeserver, by mouse and keyboard, in half a minute
```

Serve unknown addresses from `index.html`, and let browsers keep `_app/immutable/` for good. Pass `/_matrix/*` on the page's
own address to the homeserver too: Chat notices, checks that it knows the account there, and goes that way, so Chrome stops
asking leave (a CORS preflight) before each request. The homeserver needs simplified sliding sync (MSC4186).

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
| `engine.c`, `engine.ts` | `core/include/chat_engine.h`, asked of the worker in `lib/worker`, which one tab runs for all |
| `core.ts`, `worker/` | The engine in that worker: its files in Chrome's private storage, the network by `fetch`, and our own AES and SHA-2 where the phone has Apple's |
| `files.c`, `files.ts`, `ogg.ts` | Photos, films, files, voice messages, notifications and signing in |
| `call.ts` | A call, over the conversation it is in: straight from one to the other, or through [`relay/`](relay/) where their networks don't let them meet. Sealed between the two either way |
| `host.c`, `host.js` | What else `ios/host` is on a phone: opening, copying, what is kept |

Not there yet: what a screen reader needs, and an editor for emoji packs of a chat.

## How a message gets to the screen

1. **Send.** Chat shows a pending message immediately. Each chat sends in order. The engine
   saves the server's copy and removes the pending send in the same transaction. Attachments
   up to 128 MiB can resume after a restart. A photo goes as AVIF with a small JPEG and a BlurHash,
   encrypted like it, so a chat full of photos never decodes the originals. On the iPhone a video goes as HEVC
   from the phone's own chip: larger than AV1 would be, and made in a fraction of the time and the battery.
2. **Read.** The server gives Chat ordered runs of events. A backward page token marks a gap.
   Scrolling and background history use the same code to fill it. The message ID identifies a
   repeat, even when several messages say “ok” at the same time.
3. **Search.** The encrypted store finds the current text of each message, inside words too.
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

### Calls

In the web app. Each person's sound and pictures go straight to each of the others, encrypted between the two (WebRTC), as HEVC from
the chip where both can. The room says who is in a call; what two browsers have to tell each other before they meet goes through their
own encrypted line, device to device. Where two networks don't let people meet, [`relay/`](relay/) carries their packets, which it can't
open: one UDP port, 1 MB of memory, and never anything to or from outside a call.

Only Chat itself can join, not other Matrix apps. In a room whose settings keep its state to admins, an admin starts the first call; it is open to everybody from then on.

### Engine

[`core/`](core/) is one engine for the iPhone and the web: sync, sending, search, encryption and what the screens show.

| | |
|---|---|
| `include/chat_engine.h`, `capi.c` | All an app sees of it. Whoever calls never waits |
| `engine.h` | How it works inside: one turn at a time, given away while something waits |
| `sync.c`, `live.c`, `timeline.c`, `history.c`, `send.c` | Messages, as they come, as they are shown, back to the first, and out |
| `archive*.c` | The account's store, on [a database of our own](https://git.aza.network/aza/std): encrypted, whole whenever the power goes, and opening a chat doesn't wait for history being written. A search looks through pages as they're shown |
| `old_sqlite.c`, `archive_import.c` | Takes over what the app kept when it was on SQLite. Goes when nobody has that any more |
| `olm.c`, `machine*.c`, `verify.c`, `secrets.c` | End-to-end encryption: Olm and Megolm, devices and trust, verifying, recovery |
| `machine_import.c` | Takes over what the engine before this one left. Goes when nobody has that any more |

The iPhone app and its notification extension share one copy of it, 1.3 MB. On the web one tab runs
[the worker](web/lib/worker/) that holds the store and the others reach it; when that tab closes another takes over.

## Build and test

```sh
core/apple.sh phone                    # the iPhone's framework, in ios/build
core/make.sh                           # the engine on this Mac, for the tests. SAN=address,undefined: under that
bun run check
core/tests/tools/store_bench.sh        # what the store costs
bun run test                           # the engine against a homeserver of its own, on azalab-1
bun web/tests/real.ts                  # the web app, two people in a Chrome driven by web/tests/chrome.ts
bun web/tests/pictures.ts              # pictures of every kind: drawn, opened whole, never fetched twice. PLAIN=1: not encrypted
core/tests/tools/pictures.sh           # the pictures' store once it is full
ios/tests/build.sh && ios/tests/all.sh # the iPhone app on this Mac, without a phone
ios/tests/real.sh                      # and against a homeserver
ios/scripts/deploy.sh                  # onto the iPhone
```

A push to `main` releases the web app by itself, in seconds. What its server runs follows with the server's own next update:

| | |
|---|---|
| [`push/`](push/) | The push gateway, from the homeserver on to Apple: one C program. It learns the ids of messages, never what they say |
| [`relay/`](relay/) | The relay for calls |

```sh
push/make.sh OUT && node push/test.mjs OUT                    # LIVE=1: Apple's real servers too
cc -std=gnu23 -O3 relay/relay.c -o OUT && node relay/test.mjs OUT   # BENCH=1, on Linux: how much it carries
RELAY=ADDRESS:PORT bun web/tests/real.ts                      # the web app's test, its call only through that relay
```

The tests start isolated homeservers on `azalab-1` over SSH: see [homeserver.ts](tests/homeserver.ts) for local options.
