# Chat

A Matrix web client: matrix-rust-sdk compiled to WebAssembly, running in a SharedWorker, with a
Discord-style SvelteKit UI.

## Run it

```sh
bun install
bun run dev      # http://localhost:5280
bun run build    # static SPA in build/
bun run compress # its .br/.gz copies (large files cached by content)
VITE_DEMO=1 bun run dev   # the UI on fixture data, no account needed
bun run sdk      # rebuild the SDK to wasm (~25 min cold, ~3 min with sdk/.build kept), only when bumping or patching it
```

The SDK's wasm and generated bindings are committed (`src/lib/sdk/generated`), so building the
site needs only Bun. `bun run build` writes a static site (every route falls back to
`index.html`); `bun run compress` adds `.br`/`.gz` copies, taking the large files' (the SDK's
wasm) from a cache keyed by their contents, so it takes seconds rather than a minute.
`_app/immutable/` can be cached forever.
`VITE_HOMESERVER` sets the server the sign-in screen suggests.

`bench/` measures the production build end to end against a real homeserver, in Chromium:
signing in from far away, coming back, switching rooms, scrolling, typing, traffic, idle, and
every SDK crash (see `bench/README.md`). Run it before and after anything that might be slower.

## Deployment

chat.aza.network, served by the homelab's front door (`~/repos/homelab`) behind Authelia, open
to every Authelia user. The flake builds the site (`nix build`); dependencies come from
`bun.nix`, so run `bun run nix:lock` after changing them. A push to `main` is live in
seconds: the homelab builds it and swaps what the front door serves (its `modules/sites.nix`),
without waiting for CI, which runs alongside. The homelab's pin follows by its usual route.

## How it fits together

```
tab ─┐                         SharedWorker (one per origin)
tab ─┼─ MessagePort ──────────▶ hub.ts: requests + topics
tab ─┘  plain data only          └─ matrix-rust-sdk (wasm): Client, SyncService,
                                    RoomListService, Timeline, Encryption, WidgetDriver
                                    └─ IndexedDB (state, crypto, event cache, media)
```

- **One client per origin.** The SDK lives in a SharedWorker, so every tab shares one client, one
  sync loop and one crypto store (two clients on one IndexedDB crypto store corrupt it). Where
  SharedWorker is missing (Chrome on Android) the tab that wins a Web Lock runs it as a
  dedicated worker.
- **Plain data over the port.** uniffi objects can't be posted, so the worker owns every SDK
  object and sends the UI plain snapshots and diffs (`src/lib/protocol.ts`): room summaries with
  ops on the ordered id list, timeline items with ops mirroring the SDK's VectorDiffs. Topics are
  reference-counted across tabs: the first subscriber opens a timeline, the last one closes it,
  and late subscribers get the current snapshot.
- **Simplified sliding sync only** (MSC4186, stable or unstable prefix). Sign-in refuses servers
  without it. Tested against Tuwunel; Synapse supports it natively.
- **Sign-in** uses the spec OAuth 2.0 API with dynamic client registration, in a popup so the
  tab (and the worker holding the OAuth state) stays alive. Password sign-in is only offered
  when the server has no OAuth. On a loopback origin the client URI is `https://aza.network`,
  since authorization servers require an https client URI.
- **Media is authenticated**: bytes come through the SDK (which decrypts them) and become blob
  URLs held in an LRU (`src/lib/client/media.ts`). Never a bare `<img src>`.
- **Calls**: Element Call (`@element-hq/element-call-embedded`) is self-hosted under
  `/element-call/` and runs as a widget. The SDK's widget driver (`newVirtualElementCallWidget`,
  `makeWidgetDriver`) runs in the worker; the tab relays the iframe's postMessage traffic both
  ways.

### Layout

`src/lib/worker/` is the SDK host (session, rooms, timeline, crypto, calls, spaces and members in
`social.ts`). `src/lib/client/` is the UI's state (Svelte 5 runes) and helpers;
`src/lib/components/` the UI. Spaces come from the SDK's SpaceService; Home, DMs and each
space's categories are views over the one room list.

## The SDK build

`sdk/build.sh` checks out matrix-rust-sdk at the latest release (`matrix-sdk-ffi-0.20.0`) and
builds `bindings/matrix-sdk-ffi` for `wasm32-unknown-unknown` with uniffi-bindgen-react-native's
`web` flavour, features `js` + `indexeddb` (plus the FFI's other default features that run on
wasm). It's resumable: checkouts and cargo's target dir live in `sdk/.build`.

What it has to work around, and why:

- **uniffi 0.32.** SDK 0.20.0 moved to uniffi 0.32 (ruma 0.17 requires it), but
  uniffi-bindgen-react-native's releases still pin 0.31. `sdk/patches/ubrn-uniffi-0.32.patch` is
  upstream PR jhugman/uniffi-bindgen-react-native#468 merged onto the 0.31.0-8 release. The
  generated wasm crate's `uniffi-runtime-javascript` dependency is `[patch]`ed to the ported crate.
- **From element-hq/aurora's build script, still needed:** dropping the FFI's forced
  `experimental-search` (tantivy doesn't build for wasm32) and pinning `tracing-appender` to
  0.2.4 (0.2.5 pulls in `symlink`). The two-pass workspace dance stays too. Aurora's SystemTime
  patch is no longer needed.
- **`sdk/patches/sdk-ffi-web.patch`**, our changes to the FFI:
  - QR code device verification (`generate_qr_code`, `scan_qr_code`, `confirm_qr_code` and a
    `did_scan_qr_code` delegate callback); the FFI only had emoji/decimal SAS.
  - Exports that only exist off-wasm (`HttpClient`, key export/import to files) are made
    consistent between the native metadata build and the wasm build, which otherwise fails to
    link.
