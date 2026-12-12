# Chat engine and client rebuild, 13 December 2026

The [first pass](rebuild.md) at `cf2e29c` was a performance refactor. This follow-up replaces the account lifecycle, task ownership, sync application, room residency and transactional writing, history scheduling, search planning, web connection and preview layer, and iPhone observation and delivery paths. The clients still use the existing visual language and many existing view components. Matrix encryption, the protocol and wire types, compatible on-disk records, attachment codecs and the separate vmhs homeserver remain in use. This is a substantial architectural rebuild with retained code.

[Measurements](overnight-results.json) include the earlier reference, intermediate experiments, regressions and the selected versions. These local tests cannot establish the absence of bugs or a uniform 10× improvement.

## Decisions and evidence

- The [2026 Matrix SDK changes](https://github.com/matrix-org/matrix-rust-sdk/blob/main/crates/matrix-sdk/CHANGELOG.md) and the [Matrix specification](https://spec.matrix.org/latest/client-server-api/) informed the compatibility tests. Each account owns its pending tasks, poll, retry deadlines and cancellation. A sync response applies events and receipts before the transaction advances its cursor. Writing an acknowledged journal prefix cannot remove a later edit.
- [SQLite's WAL format](https://www.sqlite.org/fileformat2.html#walformat) and [checkpoint behaviour](https://www.sqlite.org/wal.html) informed the browser write path. A [single-owner OPFS store](https://sqlite.org/wasm/doc/trunk/persistence.md) coalesces consecutive uncommitted WAL frames, forwards commit headers and syncs immediately, and can reuse the most recent 2 MiB for checkpoint reads. The original log format is unchanged. The native app still uses its dedicated SQLCipher writer thread. Tests cover IO failure, rewind, rollback, restart, truncation and stock SQLCipher recovery of a live file copy.
- [SQLite FTS5](https://sqlite.org/fts5.html) supports substring searches through the trigram tokenizer. For a single room, the planner uses two index seeks to restrict the row ID range and keeps the room filter. Very small scopes and common words use recent rows. Short terms retain the folded text comparison. Both clients show the local results first. Each request can advance at most one page of incomplete history. A cancellation leaves at most that step outstanding for the search.
- [Browser task priorities](https://developer.mozilla.org/en-US/docs/Web/API/Scheduler/postTask) and [yielding](https://developer.mozilla.org/en-US/docs/Web/API/Scheduler/yield) informed work scheduling in the worker. Browsers without these APIs use timers. Spare preview slots hold real message rows for nearby conversations, loaded at idle. A preview never sends a read receipt, requests history or creates a live subscription. Encrypted preview writes commit together and reject stale keys across tabs.
- [Apple's responsiveness guidance](https://developer.apple.com/documentation/xcode/improving-app-responsiveness), [WWDC26 performance sessions](https://developer.apple.com/videos/play/wwdc2026/8003/) and [ScrollPosition](https://developer.apple.com/documentation/swiftui/scrollposition) informed per-row observation, coalescing complete Swift frames and scrolling to registered identities. The local goal is a first visible response in under 100 ms, preferably the next frame. Measure completion independently. [Power Profiler](https://developer.apple.com/documentation/xcode/measuring-your-app-s-power-use-with-power-profiler) needs device measurements. CPU time and simulator performance cannot establish battery savings.

## Shared Rust engine

Apple M5, arm64. Five pairs of direct, interleaved optimized test binaries measured with `/usr/bin/time -l`. Real SQLCipher and FTS5 process 32 synthetic sync responses of eight rooms each, 100 plaintext events per room. The benchmark visits all 256 rooms once, then repeatedly visits four. It checks the last event, visible rows and residency. It excludes network and message decryption. Peak RSS covers the entire process.

| Median of five | cf2e29c | New writer |
| --- | ---: | ---: |
| Ingest, ms | 585.23 | 534.42 |
| CPU seconds | 0.62 | 0.59 |
| Peak RSS, decimal MB | 79.33 | 44.38 |
| Decoded events after ingest | 25,600 | 800 |
| Sweep p95, µs | 86 | 177 |
| Repeat p95, µs | 83 | 84 |

The second series added a close, reopen, restore and preview check to the new binary and ran while other builds were active. Peak RSS was 79.54 versus 45.19 MB, ingest 659.07 versus 617.12 ms, cold p95 95 versus 194 µs and repeat p95 97 versus 94 µs. The eight-room cache trades cold reads for bounded memory. The separate 1,000-row projection test took 18.30 versus 19.76 µs per arrival in this pair. The major projection improvement was already in the first pass. The original `bcfffef` figure of 794.16 µs came from that earlier study.

## Search

Each row below is the median of five interleaved queries after warm-up. The fixture has 39,325 events across five rooms, with contiguous timestamps per room and synthetic English text. Every implementation must return the same ordered event IDs. The previous cutoff uses the same new ASCII folding shortcut as the selected planner. A popular word is present in every message. A rare word occurs once per room. Results on interleaved and multilingual real histories will vary.

| Room size and term | Direct scan, µs | Full index, µs | Index first, µs | Previous cutoff, µs | Selected, µs |
| --- | ---: | ---: | ---: | ---: | ---: |
| 25, rare | 18 | 48 | 47 | 20 | 20 |
| 300, absent | 81 | 22 | 21 | 87 | 30 |
| 3,000, rare | 698 | 49 | 47 | 736 | 57 |
| 12,000, rare | 3,018 | 59 | 53 | 3,188 | 65 |
| 12,000, popular | 89 | 6,308 | 6,218 | 283 | 95 |
| 24,000, popular | 79 | 217 | 223 | 487 | 84 |

## iPhone

Five optimized Swift runs on the Mac, using the real room and diff reducers. Median time was 6.33 ms for 10,000 single-room updates in a 2,000-room directory and 8.00 ms for 2,000 consecutive decoded diffs. These are aggregate model times. They exclude SwiftUI drawing, network and physical device power.

The signed iOS 27.2 Simulator used a separate bundle ID and a disposable vmhs fixture. Checks included sign-in, sending and independently verifying one event, switching chats, global and in-room search, jumping more than 1,000 messages back, foreground exit, draft restoration after an app update, session recovery, signing out and signing in again. The run found and fixed a silent keychain failure and offscreen search jumps. No real account was used.

## Browser

Headless Chromium, 1440 × 900 at 2× scale. Each build used a separate clone of the same vmhs seed with 177 rooms and a 3,000-message General conversation. Initial sign-in and the far return simulated 300 ms round trip and 7 Mbit/s. The near return used 20 ms and 100 Mbit/s. Interaction tests used the local link. Some builds and tests overlapped on the host. These are individual observations and can vary with scheduling, memory pressure and network conditions.

| Measure | bcfffef | cf2e29c A | cf2e29c B | Final A | Final B |
| --- | ---: | ---: | ---: | ---: | ---: |
| Sign-in to all rooms, s | 6.76 | 6.23 | 5.92 | 7.49 | 9.04 |
| Near return to messages, ms | 220.9 | 94.9 | 93.1 | 97.5 | 90.8 |
| Far return to messages, ms | 399.8 | 397.2 | 405.8 | 390.6 | 381.7 |
| First switch p95, ms | 147.0 | 115.1 | 64.5 | 15.9 | 18.0 |
| First switch maximum, ms | 414.2 | 199.1 | 330.9 | 22.9 | 18.9 |
| Repeat switch p95, ms | 65.5 | 14.9 | 19.2 | 21.2 | 20.6 |
| Repeat switch maximum, ms | 97.9 | 15.0 | 19.8 | 25.9 | 21.9 |
| First live response p95, ms | — | — | — | 63.6 | 31.3 |
| Repeat live response p95, ms | — | — | — | 31.7 | 46.9 |
| Typing to frame p95, ms | 18.9 | 19.4 | 20.0 | 18.4 | 18.3 |
| Send to local echo, ms | 20.8 | 12.8 | 15.7 | 17.1 | 3.0 |
| Open emoji picker, ms | 381.0 | 111.6 | 106.2 | 25.2 | 34.4 |
| Open search panel, ms | 13.4 | 3.6 | 6.3 | 3.4 | 6.7 |
| Scroll to 1,500+ messages, s | 5.80 | 1.31 | 1.30 | 1.22 | 1.23 |
| Scroll CPU, s | 3.65 | 0.81 | 0.89 | 0.87 | 0.70 |
| Worst scroll frame, ms | 16.8 | 16.8 | 16.8 | 16.8 | 16.8 |
| Retained DOM nodes | 145,641 | 5,109 | 4,402 | 5,033 | 5,113 |
| Retained page JS heap, MB | 73.46 | 11.14 | 10.73 | 10.46 | 11.49 |
| RSS after scrolling, MB | 916 | 1,028 | 1,041 | 809 | 1,031 |
| Traffic CPU over 20 s, s | 3.70 | 2.93 | 3.82 | 3.68 | 3.12 |
| RSS after traffic, MB | 544 | 822 | 975 | 941 | 713 |
| Idle CPU over 20 s, s | 0.555 | 0.160 | 0.248 | 0.261 | 0.249 |
| Idle RSS, MB | 361 | 652 | 905 | 653 | 687 |
| SDK crashes | 0 | 0 | 0 | 0 | 0 |

The switch timer ends on the first sampled frame with messages from the destination and none from the previous room. The separate live timer waits for a worker-backed timeline. The two final runs each sampled 24 first switches and 25 return switches through the top of the room list, with about 500 ms after each paint. The highest time until messages appeared was 25.9 ms. The slowest live timeline took 149.2 ms. The loop does not include a jump to a distant, uncached room. Frame sampling cannot measure physical display latency. A local echo shows pending work. It does not imply server delivery.

The scroll workload counts loaded messages, then checks four distant positions for visible, distinct rows. Page heap and node retention are measured after forced collection. RSS sums Chromium renderer and GPU processes, includes memory outside the JS heap and can double-count shared pages. It increased under incoming traffic against the original release. Traffic injects 280 messages over 20 seconds across 21 rooms. Background history and indexing may continue into the idle phase.

The numbered runs in the data record the experiments in order. Runs 1–3 changed delivery, emoji loading, cache size and checkpoints. Runs 4–7 compared delaying archive work for 850 or 125 ms after navigation. A longer pause shifted more CPU into the traffic phase. Runs 8–9 used 200 ms and an earlier compression dictionary. Runs 10–11 added idle reads for nearby conversations. Run 11 reached only three distinct rows in four large jumps. Runs 12–13 added WAL batching and preserved the more recent scroll when resize and drag events overlap. Final runs 14–15 added a stable anchor for a short search context and read the selected encrypted tail with the directory at startup.

Two separate instrumented runs reached all 80 jump targets each. The first recorded 128 worker intervals over 40 ms, the longest 278 ms. With batched WAL writes and the scroll fix, these counts were 32 and 207 ms. The probe times a 6 ms heartbeat and records synchronous storage calls during the gap. It changes scheduling and does not attribute every delay to disk. Use `BENCH_IO=1` for the diagnostic.

## Release checks and limitations

- The Rust library tests cover ownership, ordered updates, recovery, cancellation and search. The standard run skips four benchmark entry points. The separate timings above exercise those workloads. Clippy completed for native and WebAssembly, with suggestions about nested conditionals and a test iterator.
- The browser and native Matrix driver exercise multi-tab failover, a nonresponsive worker, account switching, requests that finish after navigation, stale credentials, attachments, encrypted history, repeated timestamps, reactions and edits. The browser tests include four distant scroll positions across three viewport changes and a search hit at the beginning of a short context. They confirm the hit stays in view after a forward page and a rejected jump.
- The last change after the timing runs moved local sign-out ahead of waiting for server revocation. A browser test holds the response and verifies both tabs show sign-in and the stored session is gone. A signed simulator run delayed logout by 15 seconds and verified the screen before the response, the eventual HTTP 200 and the signed-out state after relaunch. Both clients serialize the next account with cleanup.
- Full room loading at sign-in was slower than the reference in the final pair. Near and far returns, active switching and cold sign-in have different costs. A previous [service worker experiment](https://git.aza.network/aza/chat/commit/6773d72abac54b49a0145382e7ae20b293824486) reduced return latency at the cost of keeping a large renderer alive. This build uses ordinary navigation and the encrypted cache. It still needs the first network round trip.
- Live calls, production account sign-in, delivery through APNs and physical iPhone energy use were outside the measured workloads. CPU seconds, RSS, JS heap and retained event counts describe different costs. No overall 10× claim follows from a fast individual operation.

## Reproduction

Run the [browser workload](README.md) against a fresh clone of the same seed for every candidate. Reusing an instance after injecting traffic changes the room order. The checked-in bindings must match the Rust sources.

```sh
(cd sdk && cargo test --lib)
(cd sdk && cargo test --lib perf::working_set -- --ignored --nocapture)
(cd sdk && cargo test --lib perf::incoming -- --ignored --nocapture)
(cd sdk && cargo test --lib query_plans -- --ignored --nocapture)
(cd ios && swiftc -O -whole-module-optimization Chat/Matrix/{Convert,Mailbox,ConversationFrame,Wire}.swift scripts/bench-stream.swift -o build/bench-stream && build/bench-stream)
bun run check
bun run test
```

The benchmark-only working-set harness was also compiled against the retained earlier engine. Only the selected engine and clients ship. The series preserve measurements of intermediate experiments whose binaries are not in the repository.
