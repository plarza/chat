# Benchmark

The [daily-use report](daily.md) covers the shorter repeated browser and iOS simulator workloads, separate input and readiness timing, and the layout comparison.

The app's production build, end to end against a real homeserver, in headless Chromium: the first
visit and sign-in, coming back, switching rooms, scrolling back through history, typing, incoming
traffic, sitting idle, and opening each panel. Timings are taken in the page to the frame; CPU and
memory are the browser's own; every SDK crash is counted. It plays a visitor 300 ms away on
7 Mbit/s, one 20 ms away, and (for the UI) a local link.

```sh
# A homeserver to run against, in another terminal: matrix.aza.network's vmhs, on azalab-1
# (tests/homeserver.ts), with logins unthrottled (the run signs in each time). It prints its URL,
# for BENCH_HS, and runs until interrupted.
bun tests/homeserver.ts chat-bench bench.local bench

cd bench && bun install && cd ..
bun bench/seed.ts                     # once: ~200 rooms, a 3,000-message room, avatars, unreads

VITE_HOMESERVER=http://localhost:8019 bun run build && bun run compress
node bench/run.ts build after         # → bench/.data/after.json (about 5 minutes)
node bench/compare.ts before after    # the table
```

The app is served on :5390 as the front door serves it (precompressed copies, the same cache
headers), and the homeserver through a proxy on :8019; both share one simulated link.

For the optional storage diagnostic, run `BENCH_IO=1 node bench/run.ts build trace`.
This instruments synchronous file operations in the isolated worker and repeats the four
large jumps 20 times. It counts worker timer intervals longer than 40 ms and records
the longest as a duration plus per-operation arrays of call count, total milliseconds,
longest call in milliseconds and total buffer bytes. Tracing changes timing. Run
the ordinary benchmark separately for comparison. The [December study](overnight.md)
includes the native and Swift workloads and the browser results.

## Encrypted session endurance

Run `bun bench/soak.ts build 256 65536` after the production build above.
The arguments are the site directory, round count and milliseconds between
round starts. Use `16 0` for a quick run. This starts its own disposable vmhs
and Chromium, with the native engine as the second participant. It alternates
normal sends, brief outages, a tab handoff and a reload with the native store closed between rounds, checking the order
and count of decrypted messages across token refreshes. A failed round logs
its phase and exits with a failure status.
