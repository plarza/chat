# Daily use, 13 December 2026

The [run summaries and interaction distributions](daily-results.json) compare the previous release `a6c34a8` with client revision `627277f`. The [engine report](overnight.md) covers the earlier work separately. Both clients used isolated accounts on vmhs. No production conversation was used.

## Scope

Web now uses a bounded, positioned room list with a separate order for keyboard navigation. Visible rooms, focus and adjacent keyboard targets share one coordinate system. At the initial size 29 of 177 rooms were mounted. The benchmark also opens the last room and navigates back with the keyboard after timing. Chat search covers the entire list. Browser find can only see mounted buttons. The conversation header now constructs the controls for the current layout. The composer owns the identity behind a selected mention or emoji for the life of its draft. Height changes update a prefix sum tree instead of reconstructing all row positions. Selection, playback, anchor correction and jumps still operate on the corresponding message identities.

On iPhone the new navigation root hands off the route's timeline and draft to the screen. Each lazy timeline cell receives one immutable frame. Membership, order and section changes publish a new inbox structure, while a changed preview updates its row. Search in a missing space has an empty scope. Reply and edit targets exclude one another. A submitted draft clears the saved text immediately. A failed preparation returns to the originating account and route. Disk persistence covers draft text. Extra metadata is held in memory.

These changes replace key UI paths. They retain the existing appearance, message content renderers, many settings and secondary screens, platform frameworks, the previously rebuilt shared engine, Matrix protocol and encryption, media codecs and vmhs. There is no measurement supporting a gain from implementing custom cryptography or codecs. This workload does not stress video encoding. [Matrix's client API](https://spec.matrix.org/latest/client-server-api/#end-to-end-encryption) defines the interoperability requirements. Apple's [VideoToolbox](https://developer.apple.com/documentation/VideoToolbox/kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder) can select a hardware decoder where available.

## Reading the measurements

Each comparison averages two runs per revision. CPU is accumulated process CPU time divided by elapsed wall time. One fully occupied core is 100%. Memory is time-weighted using trapezoidal integration. Units are decimal MB. Small differences can be noise. Local builds and test runners shared the host during some runs.

| Workload and measure | Previous release | Rebuilt UI | Change |
| --- | ---: | ---: | ---: |
| Web renderer and GPU RSS | 848.6 MB | 843.8 MB | −0.6% |
| Web CPU | 8.19% | 7.38% | −10.0% |
| Simulator app physical footprint | 77.9 MB | 73.1 MB | −6.2% |
| Simulator app RSS | 476.5 MB | 488.6 MB | +2.6% |
| Simulator app CPU | 14.97% | 14.30% | −4.4% |

None of the whole-app measurements reached a tenfold reduction. The final web runs differed by 171 MB in RSS. The change in average web memory was much smaller than that variation. The blank Chromium control alone averaged 520 MB. The simulator's second tour took less CPU than its first on both versions.

The production web script collected 172 input events per revision. Estimated feedback averaged 15.4 ms before and 13.4 ms after, with 95th percentiles of 46.3 and 46.1 ms and maxima of 121.6 and 56.7 ms. The slowest final selector observation was 71.3 ms for the emoji picker. The new local echo appeared in 10.4 and 25.0 ms. The iPhone simulator's next frame target after a press was 21–43 ms away. Release to the first frame target after nonempty messages appeared took 166 and 281 ms on the first room, then 70–98 ms on subsequent opens. The first room is still slower than the 100 ms response target. These samples cannot establish instant interaction everywhere.

In the isolated height-change benchmark, median speedups were 4.8× for 200 rows, 39.7× for 2,000 and 194.1× for 10,000. This measures the JavaScript layout computation only. The screen, rendering and storage costs are excluded.

### Web

A release build at 1440 × 900 with device scale 2 ran in headless Chromium on macOS. After login, General and 30 seconds of warmup, each session reads, switches rooms six times, returns to General, scrolls both ways, types and sends a message, visits members, searches, opens emoji, room settings, account settings and the switcher, and finishes with 14 seconds of reading. The recorded interval is about 46 seconds. Renderer and GPU process CPU counters come from Chromium. Their RSS is sampled about every 500 ms. Summed RSS can count shared pages several times. This includes spare renderer processes and excludes the main browser, network service, test driver and server. A blank-page run is a control, not a quantity to subtract to infer private Chat memory.

The event probe times click, key, input and wheel event timestamps to a timer after the next animation frame. It estimates when feedback could be shown. It does not establish actual display time or [Interaction to Next Paint](https://web.dev/articles/inp). Keystrokes can emit several events. The separate selector observations include automation overhead. The send measurement ends at local echo, before server acknowledgement. Queries in the final run start at the first input, while the original selector timer started at Return. The script checks for page errors.

An independent diagnostic uses `CHAT_INTERACTION_BENCH=1 bun test tests/` with the normal test dependencies. Start with a fresh `bench/.data/interactions.jsonl`. [The test hook](interaction-probe.ts) samples trusted inputs in visible, top-level Playwright test pages created through tests/support.ts. Each row contains the suite, viewport class, element type, event kind and delay only. Pages that navigate away before the callback can drop observations. These tests use development builds, test accounts and synthetic inputs. Do not combine their timings with the release workload or infer that every possible user interaction was covered.

Across 89 tests in 17 files, 252 captured browser events averaged 22.9 ms with a 67.3 ms 95th percentile. Two touch-start timers exceeded 100 ms. Four repeats of `CHAT_INTERACTION_BENCH=touch bun test tests/touch.test.ts` logged dispatch delays up to 12.1 ms and post-frame timers up to 111.8 ms for touch-start. The last two also recorded animation-frame callbacks, which began within 27.3 ms for touch-start. In the 110.1 ms sample the frame callback ran at 22.8 ms, with most of the delay occurring before the subsequent timer. Treat these as separate observations. Neither callback proves when pixels changed. Results are in `isolatedTouchMs`, with `dispatch` for listener entry, `frame` for the callback and `ms` for the timer.

### iPhone

The first baseline included a sign-in in the same app process. Its 101.4 MB average footprint made the first comparison look unusually favorable. To control for that, the previous client sources were built again at `a6c34a8` in the same isolated app, with the same saved login and fixture as the final build. The main comparison uses this second baseline, including one first tour after launch and one immediate repeat on each build. Both original runs are retained in the data. Two tests cannot distinguish small differences reliably.

The 45-second Release simulator workload uses a 402 × 874 point viewport. From the inbox, visit Faye, Gus, Xena, Dina, Faye, Gus and General, returning between chats. Stay in General for the rest of the interval. The 13 presses take approximately 17 seconds with automation settling. The Darwin sampler takes app-only measurements every 250 ms. Physical footprint is more relevant than RSS for private memory on this simulator. This is a room-switching and reading benchmark. Scroll, search, jump, typing, draft recovery, send with and without the keyboard, and relaunch were exercised separately. It does not provide physical iPhone energy, network or thermal data.

Two independent instrumented launches used a passive gesture recognizer and a one-shot display link. The timestamps represent the next target frame after touch-down, touch-up, inbox appearance, room appearance or a nonempty list. A target frame can be missed. The first room includes cold initialization. Automated gesture duration and video overlay timing include tool overhead, so they are excluded. An experiment creating one unused text view after the inbox appeared averaged 224 ms to first messages versus 224 ms without it. The experiment was removed. The diagnostic is excluded unless the simulator build sets `CHAT_BENCHMARK`.

## Reproduction

Use the [seed instructions](README.md) and a fresh disposable clone per web run. Build with the loopback proxy specified there. Run `node bench/daily.ts build day2` and `node bench/daily.ts --blank` on an Apple Silicon Mac with Playwright Chromium. Keep each run's label distinct. For an isolated simulator app, run `python3 bench/sim-usage.py PID 45 bench/.data/ios2.json` immediately before the device tool's batch using [room-tour.json](room-tour.json). Confirm the initial room order before replaying the coordinates. Keep the app process alive for the whole sample. The optional diagnostic writes only timings in the app's Caches directory as `chat-interactions.csv`.

For the layout comparison, run the two commands atop [resize.ts](resize.ts). Each of five timed trials after warmup processes 500 batches of twelve changed heights and computes a visible window. Order alternates and matching output checksums are required. The separate regression tests compare coordinates against fully rebuilt layouts. [daily-report.py](daily-report.py) aggregates the labeled samples and probe CSVs. The report includes intermediate experiments as well as the two selected builds.
