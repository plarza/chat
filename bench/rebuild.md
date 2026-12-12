# Chat performance study · 13 December 2026

## What changed

The Matrix protocol, vmhs, SQLCipher files, account keys and client bindings stay compatible. The shared Rust engine now maintains an ordered room index and per-view event positions, relation targets, reader positions and immutable display rows. Appends extend the index. Changes that move existing positions trigger reindexing. Reactions and receipts invalidate their affected rows. The native database has a single FIFO owner per open store and drains queued work on close. Background history waits for actual work or a retry deadline.

The web client windows messages by measured height. It tracks the row and offset at the viewport edge on prepend, pins interactive rows and avoids starting media and presence work for distant rooms. In-memory room previews have a 720-item upper bound. The engine supplies the read position with the snapshot. A cached preview can paint but cannot send a receipt. The iPhone client uses immutable items with small grouping descriptors, a layout cache and a direct path for a single replacement. It updates the app badge when the count changes.

## Candidate selection

- [Matrix Rust SDK release history](https://github.com/matrix-org/matrix-rust-sdk/blob/main/crates/matrix-sdk/CHANGELOG.md) and the [Matrix client-server API](https://spec.matrix.org/latest/client-server-api/) informed checks for sync ordering, receipts, pagination and local echoes. Tests use isolated copies of the project's vmhs, with no changes to the deployed homeserver.
- [TanStack's May 2026 chat virtualization study](https://tanstack.com/blog/tanstack-virtual-chat) and [virtualizer reference](https://tanstack.com/virtual/latest/docs/api/virtualizer) describe stable identity, end anchoring and dynamic measurement. We measured three implementations in Chat, including a keyed Svelte viewport. No external virtualizer was timed.
- [SQLite's browser persistence options](https://sqlite.org/wasm/doc/trunk/persistence.md) describe the OPFS access and concurrency tradeoffs. The dedicated worker retains responsibility for encrypted storage. Data-format changes would require migration testing. The codec experiment varied Zstandard dictionary setup while keeping the same decode path.
- [Apple's WWDC26 power and performance lab](https://developer.apple.com/videos/play/wwdc2026/8003/) informed the Swift tests of item representation, update frequency and layout work. The [Power Profiler procedure](https://developer.apple.com/documentation/xcode/measuring-your-app-s-power-use-with-power-profiler) requires device measurements for a battery comparison.

## Native engine

Apple M5, arm64, Rust 1.99.1. Medians of five interleaved executions of each test binary in the same optimized development profile. The release reference is commit `bcfffef`. The starting checkout includes the uncommitted performance work that was present before this rebuild. That intermediate baseline was measured locally and has no independent commit. The first two binaries were retained before changing the engine.

| Measure | bcfffef | Starting checkout | Rebuilt |
| --- | ---: | ---: | ---: |
| 40-row view, µs per arrival | 337.43 | 66.64 | 8.42 |
| 1,000-row view, µs per arrival | 794.16 | 406.74 | 16.29 |
| Other rooms, µs per arrival | 117.28 | 28.74 | 8.64 |
| 1,000-row view, emitted bytes per arrival | 291,632 | 895 | 895 |
| Retained events in that room after close | 3,800 | 100 | 100 |
| Peak process RSS, decimal MB | 60.97 | 58.79 | 59.28 |

Each execution populates 200 rooms, then feeds 400 pre-parsed arrivals into each case. The timed section covers updating the in-memory room, refreshing projections and emitting JSON. It excludes decryption, database writes, network and drawing. Peak RSS includes setup and all rooms. The 25× speedup applies to the scrolled projection against the starting checkout. It does not measure end-to-end delivery latency.

```sh
cd sdk
cargo test --lib
cargo test --lib perf::incoming -- --ignored --nocapture
cargo test --lib perf::compression -- --ignored --nocapture
```

Run the printed native test binary directly under `/usr/bin/time -l` to measure the test without Cargo. The normal tests include a frame-by-frame comparison against a fresh projection across 160 changes, a room-order comparison with a full sort and a test of cancelled writes across close and reopen.

## Compression

One native run, 2,000 sample records and 4,000 unseen synthetic records, level 3. Every decoded record is checked byte for byte. Sizes exclude dictionary storage and SQLite overhead. These timings are native estimates for choosing candidates, with the selected browser path also exercised end to end.

| Dictionary | Setup, ms | Encode, ms | Decode, ms | Bytes per record |
| --- | ---: | ---: | ---: | ---: |
| Trained | 14.06 | 1.66 | 0.66 | 41.6 |
| 64 KiB sample | 0.160 | 2.65 | 0.66 | 42.9 |
| 16 KiB sample | 0.041 | 2.65 | 0.67 | 46.4 |
| 4 KiB sample | 0.010 | 2.66 | 0.69 | 46.3 |
| None | 0.001 | 11.90 | 6.74 | 170.9 |

Native training runs on the store thread. The browser takes a 64 KiB sample to avoid a synchronous training step on the same worker that answers the UI. Existing dictionaries continue to decode.

## Swift

Swift 6.4.2 on the same Mac, optimized whole-module build. Medians of five runs, each using 2,000 items, 400 replacements with an equality check, then 400 layout passes. The harness checks row grouping, hidden notices, deletions and thread roots. The numbers describe model work on the Mac. They exclude SwiftUI rendering, decoding and device power.

| Representation | Replacements, ms | Layout, ms |
| --- | ---: | ---: |
| Inline values | 149.20 | 24.81 |
| Indirect enum | 103.30 | 84.67 |
| Shared immutable items | 6.15 | 144.12 |
| Shared items with layout descriptors | 6.22 | 25.12 |

The last version keeps the update advantage without the shared-only layout regression. It is the version in the app. Only the selected implementation ships, so the commands rerun that version.

```sh
cd ios
swiftc -O -whole-module-optimization Chat/Matrix/Convert.swift scripts/bench-ui.swift -o build/bench-ui
/usr/bin/time -l build/bench-ui
```

## Web

Bun 1.4.5, Node 26.14.0 and headless Chromium on the same Mac. See the [benchmark instructions](README.md) and [individual measurements](rebuild-results.json). Each build used its own copy of the same seeded vmhs instance with 177 listed rooms, including General with 3,000 messages. Initial navigation uses a simulated 300 ms round trip and 7 Mbit/s. Near return uses 20 ms and 100 Mbit/s. The interaction phases use the local link. The production site points at matrix.aza.network. Only benchmark builds use the loopback proxy.

| Lower is better | bcfffef | Starting checkout | Final run 1 | Final run 2 |
| --- | ---: | ---: | ---: | ---: |
| Sign-in screen, ms | 2,122 | 2,145 | 1,653 | 1,656 |
| Sign-in to all rooms, ms | 6,757 | 6,163 | 6,231 | 5,920 |
| Near return to messages, ms | 220.9 | 98.4 | 94.9 | 93.1 |
| Far return to messages, ms | 399.8 | 421.5 | 397.2 | 405.8 |
| First room switches p95, ms | 147.0 | 98.8 | 115.1 | 64.5 |
| Repeat room switches p95, ms | 65.5 | 48.5 | 14.9 | 19.2 |
| Scroll to at least 1,500 messages, s | 5.80 | 5.38 | 1.31 | 1.30 |
| Scroll CPU, s | 3.65 | 2.79 | 0.81 | 0.89 |
| Mounted messages after scrolling | 1,520 | 52 | 19 | 16 |
| Retained nodes after GC | 145,641 | 60,973 | 5,109 | 4,402 |
| Retained page JS heap, MB | 73.46 | 28.25 | 11.14 | 10.73 |
| Renderer and GPU RSS after scrolling, MB | 916 | 1,028 | 1,028 | 1,041 |
| Typing to next frame p95, ms | 18.9 | 17.1 | 19.4 | 20.0 |
| Send to local echo, ms | 20.8 | 20.5 | 12.8 | 15.7 |
| Traffic CPU, 280 sends over 20 s | 3.70 | 3.28 | 2.93 | 3.82 |
| Traffic RSS, MB | 544 | 682 | 822 | 975 |
| Idle CPU over 20 s | 0.555 | 0.255 | 0.160 | 0.249 |
| Idle RSS, MB | 361 | 652 | 652 | 905 |
| Detected SDK crashes | 0 | 0 | 0 | 0 |

The previous release mounted every message. The starting checkout parked distant messages while retaining a slot for each. The rebuild keeps measured spacers between visible and pinned rows. The starting run crossed the scroll threshold at 1,520 messages and both final runs at 1,640. Each final run showed distinct messages at four distant scroll positions. The timed scroll excludes the subsequent forced collection and jump checks.

A heap capture found pending link previews retaining closed conversations. A second diagnostic capture on the same workload reduced detached article elements from 769 to one template. The preview queue limits concurrent requests to four, evicts old results and drops listeners on unmount. Separately, 25 repeated room switches exceeded a 12-room preview cache. Using 24 in-memory items per room instead of 60 keeps up to 30 previews in the same 720-item budget. Encrypted disk snapshots still retain up to 60 items for each of 12 rooms.

### Interpretation and remaining work

Against the starting checkout the scroll phase took about a quarter as long and used about 30% of the CPU time. Retained node count fell by more than 90%. The page JS heap fell by about 61%. Browser RSS sums several processes, can double-count shared pages and includes resources outside the page heap. It stayed near 1 GB after scrolling and rose during incoming traffic. Both typing p95 observations were slower. Traffic CPU varied across the two runs. One baseline run and two final runs cannot establish a reliable improvement across devices or loads. Some test and build work overlapped on the host.

The benchmarks cover the implementations listed here. They do not rank all runtimes or prove a universal 10× improvement. No physical iPhone was attached for power profiling. CPU time, RSS and simulator behavior cannot establish battery savings. To measure energy, use the same physical device, display brightness, battery state, network, dataset and duration per build. Record idle, sustained traffic, scrolling and media separately with Power Profiler, alternate the build order and report repeated runs with thermal state.

### Verification

The Rust tests, browser tests and native Matrix driver cover storage, pagination, local echoes, encryption and recovery, account switching, uploads, edits, rooms, reactions and thread behavior. A simulator with an isolated bundle signed into a separate vmhs fixture, opened General, sent a message, reopened the conversation, scrolled back and jumped to the latest message. A separate Matrix client confirmed the event on the server. This exercise used a test account. It did not validate production sign-in, push delivery or distribution signing.
