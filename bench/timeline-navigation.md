# Timeline navigation

The scrolling controllers in the web and iPhone clients and the detached history reader in the Rust engine were replaced together. The web height index, SwiftUI lazy stack, message rendering, live sync, encryption, storage format and vmhs are unchanged.

## Reading position

On the web, a timeline follows the latest message, holds a reading row and pixel offset, or centers a requested event. A jump mounts a window surrounding the event in one update. Page insertion and size changes correct the same position until the reader moves. A move outside the mounted range resolves through the height index. Scroll events update the window immediately. Resize notifications correct the measured offset before paint and defer changes to the observed set. See [MDN on scroll event timing](https://developer.mozilla.org/en-US/docs/Web/API/Element/scroll_event) and [ResizeObserver delivery](https://developer.mozilla.org/en-US/docs/Web/API/ResizeObserver#observation_errors).

On iPhone, the visible row IDs determine which pages to fetch. The controller checks them again when the row count changes even if the same IDs stayed visible. A single probe attached to the requested row measures its intersection with the scroll container. Paging waits for that first landing. A drag releases the target, while the highlight has a separate lifetime. This uses the relative positions recommended in [Apple’s WWDC26 session on lazy stacks](https://developer.apple.com/videos/play/wwdc2026/321/).

Both clients give a directly selected update or deleted-message placeholder an individual row, even when adjacent notices are collapsed. The user's preference for other rows stays in effect.

## History

When the requested event belongs to the connected portion of the local room history, the engine reads up to 24 records on each side using the room and sequence index. The stored upper bound freezes that window. The earlier edge can transition to the stored backward token. A missing event or a gap between the event and the present uses [Matrix event context](https://spec.matrix.org/latest/client-server-api/#get_matrixclientv3roomsroomidcontexteventid). The requested ID must match the center. The reader reverses the preceding events, keeps following events in their supplied order and tracks separate cursors for each direction. An old response can only advance the subscription and cursor that requested it.

## Reproduction

Run `bun test tests/timeline-navigation.test.ts tests/history-edits.test.ts` with the native driver built. Run `bun run test` for the vmhs and browser integration suites. The command at the top of `ios/scripts/bench-ui.swift` runs the Swift row and edge checks.

The Chrome fixture delivers a short page around a 2012 event, expands it to 3,000 rows of different heights, then adds 360 pixels above the hit. It samples the viewport center after each of 24 abrupt scroll changes and checks the first visible row across a prepend. A separate case changes the selected event mid-jump, narrows the timeline and scrolls manually before another prepend.

In the baseline run, center error was 192.75 px after page growth and 190.75 px after resizing. One of 24 frame samples had no row at the center. In three consecutive runs of the replacement, both center errors were 0.25 px and every sampled frame contained a row. Prepending moved the reading row by 0 px in both versions. These are DOM geometry samples in headless Chromium. They do not measure physical display presentation, iPhone frame rates, energy use or network latency.

The engine fixture checks a local jump and simultaneous reads in both directions across 210 numbered messages with no context requests. It also tests wrong centers, duplicate IDs, overlapping pages and a server pagination token that cycles across requests.

On the iOS 27.2 simulator, a fresh visit to the 3,000-message General room initially lost a code search result after layout. After gating initial paging and rechecking visibility, the same result (function f1050) stayed visible across successive accessibility snapshots. Three flings toward newer messages and four toward older ones moved away from it. Jump to present returned to the last message. A separate live scroll and jump to the latest left the down arrow hidden. These checks used a disposable vmhs clone.
