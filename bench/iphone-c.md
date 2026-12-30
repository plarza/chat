# The iPhone app in Swift and in C · 30 December 2026

Both apps in Release, one after the other on the same iOS 27.2 **simulator** on an Apple M5, signed in to the same account on a throwaway homeserver: about 200 chats, one of them with 3,000 messages. Everything was measured from outside, the same way for both. **Nothing here was measured on a phone**; only the sizes are a phone's.

Medians, with the least and the most and how many in brackets. Load is the Mac's load average (1 min) while it was measured.

| In the simulator | Swift | C | | Load |
|---|--:|--:|--:|--:|
| Start, until the chats' names and last messages are there | 573 ms (541–625, 8) | **402 ms** (390–465, 8) | 1.4× less | 2–14 |
| Start, until their pictures are too | 672 ms (646–697, 8) | **447 ms** (435–513, 8) | 1.5× less | 2–14 |
| First start after an install, until the names are there | 914 ms (628–1200, 2) | **462 ms** (458–466, 2) | 2.0× less | 2–14 |
| Processor time of a start, to 2 s after the list is there | 1,932 ms (1844–2077, 8) | **945 ms** (866–1278, 8) | 2.0× less | 2–14 |
| The simulator's loader, before either app's code runs (see below) | **1,098 ms** (1078–1132, 8) | 1,234 ms (1203–1629, 8) | 1.1× more | 2–14 |
| Opening a chat the first time, from letting go to its first messages | 118 ms (82–528, 12) | **40 ms** (34–57, 12) | 2.9× less | 3–5 |
| Opening it again | 110 ms (75–127, 12) | **37 ms** (15–48, 12) | 3.0× less | 3–5 |
| Opening it again, until nothing moves | 527 ms (493–559, 12) | **462 ms** (446–467, 12) | 1.1× less | 3–5 |
| Memory 12 s after the start | 45.2 MB (44.3–45.5, 3) | **42.5 MB** (42.4–42.7, 3) | 1.1× less | 3–5 |
| Memory in the long chat, thrown back six times | 98.6 MB (85.9–99.2, 3) | **56.3 MB** (48.2–57.0, 3) | 1.8× less | 3–5 |
| Memory after twelve more chats | 105 MB (91–107, 3) | **57.3 MB** (48.8–58.5, 3) | 1.8× less | 3–5 |
| Memory in the background | 78.6 MB (64.4–79.6, 3) | **50.1 MB** (44.8–50.8, 3) | 1.6× less | 3–5 |
| Processor time for the twelve chats | 5.4 s (5.4–5.5, 3) | **4.1 s** (3.8–4.3, 3) | 1.3× less | 3–5 |
| Written to disk for the twelve chats | 1.3 MB (1.2–1.5, 3) | 1.2 MB (1.1–1.2, 3) | the same | 3–5 |
| Long chat thrown: late frames a second | 0.8 (0.6–0.8, 3) | 0.9 (0.1–1.1, 3) | the same | 3–5 |
| Long chat thrown: the longest wait for a frame | 70 ms (39–73, 3) | 70 ms (50–71, 3) | the same | 3–5 |
| Threads in the list | **14** (10–15, 3) | 31 (27–31, 3) | 2.2× more | 3–5 |
| At rest in the list, 60 s: processor time, wake-ups a second (an empty app: 86 ms, 24.4) | 117 ms, 23.9 (1) | 108 ms, 24.1 (1) | the same | 3–4 |
| At rest in a chat, 60 s: processor time, wake-ups a second | 100 ms, 19.6 (1) | 110 ms, 24.4 (1) | the same | 3–5 |

| The .app built for a phone | Swift | C |
|---|--:|--:|
| As built | 55.3 MB | **40.5 MB** |
| With only the icon pictures a phone uses (`assetutil`, phone, 3×) | 48.1 MB | **33.2 MB** |
| Of that: the Rust engine | 20.7 MB (the simulator's slice) | 18.7 MB |
| the app's own code | 18.1 MB (9.3 MB if its symbols were stripped, as ours are) | 6.0 MB |
| icons and pictures | 7.4 MB | 7.4 MB |
| the rest: extensions, font, shaders, emoji names | 2.0 MB | 1.1 MB |

| Lines that aren't empty, without tests | Swift | C |
|---|--:|--:|
| The app and its two extensions | 14,300 | 29,500 |
| What it shares with our other apps | AzaList and AzaMedia: 5,900 | the drawing engine and base: 21,400 |

## Where ours is worse

- **Threads.** 13 of them are the drawing engine's picture workers (`photo.m`: 8 that look for pictures, 4 that decode, 1 for large ones). They are made once and sleep until there is a picture. In 24 s at rest, looked at every 2 ms, none of them was ever running. Starting them when they are needed and ending them after a while would bring the number down to the Swift app's, for a little more time at the first picture. Left as it is.
- **The loader.** The simulator finds every linked framework by comparing it with all those loaded before. We name 30 in `project.yml`, and that costs about 140 ms more. A phone should not have this cost, as it keeps the frameworks already linked together; that wasn't measured.
- **Lines.** What SwiftUI and UIKit did is now ours.

## What to know about the numbers

- Starts count from the program's own beginning, not from the process's, because of the loader. At a load of 7 to 31 the loader alone took 1.9 to 6.7 s in both apps.
- At rest neither app can be told from an empty one: T3's device panel loads a helper into every app in the simulator (`libSimPasteboardReader`), and it wakes them about 20 times a second. Each was measured once.
- "First messages" is the first frame with a strip of the chat's page on the screen, while it still slides in. The Swift app's page also moves up as it comes, so its number may be a frame or two (17 to 33 ms) too high. From asking for a touch until it is made takes 16.5 ms, which is taken off for both.
- The C app shows "Verify this device" over the list and the Swift app doesn't. The Swift app doesn't take a swipe back while its messages still glide, so both were left by the arrow.
- The Swift app's Rust library had no slice for a phone, so its simulator slice was relabelled as one to link and weigh the app. Our two slices differ by 0.4%.

## How it was made

- Swift: `~/aza/chat`, branch `rebuild`, 5b3e68b, with `ui` 1a4abd2 and the Rust library it had on this Mac (25 December).
- C: `~/aza/chat-c` 1d3b366 and `ui-chat` 603213f, each with what wasn't committed at 23:26 (18 and 3 files), and the engine built at 23:26. The engine was built once more at 23:54, after the timing, with one fix to what search finds when a correction is deleted; that build wasn't timed.
- Both copies have their own app id, group and keychain service, and are otherwise unchanged.
- Order: starts C–Swift, tours Swift–C, C–Swift, starts Swift–C, tour Swift–C, at rest C–Swift (list), Swift–C (chat). All seven pairs were kept; the rule was to repeat any above load 64.

In `iphone-c/`:

| | |
|---|---|
| `snapshot.sh`, `build.sh`, `sizes.sh` | copy our app, build either copy, weigh it |
| `probe.m` | the screen's frames and the kernel's numbers for a process, from outside |
| `runner/` | makes the touches; asks the apps nothing |
| `begin.c` | loaded into both at a start: writes down when their own code begins |
| `campaign.py` → `turn.sh` → `in-turn.sh` → `measure.ts` | the series, each pair in its turn on the shared simulator |
| `report.ts`, `floor.ts` | the table; what the measuring itself costs |
| `pictures.sh`, `check.ts` | the frames a run's numbers came from. Look at them first: one gesture that doesn't arrive and a tour measures something else |
