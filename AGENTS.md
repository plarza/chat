# Working on Chat

## UI work is done when the tour says so

A screen isn't finished because it builds, or because one screenshot of it looked right. It's
finished when every screen it touches has been seen, in every state, by something that didn't
build it.

1. **Find the stops it touches.** Every screen and state is a stop in the tour: `ios/UITests/Tour.swift`
   for the iPhone, `tests/tour/web.ts` for the web. If what you're changing isn't on the tour
   (a new screen, a sheet, a state such as "a pinned photo" or "a name too long for its row"),
   add the stop first. Give it the data it needs in `tests/tour/world.ts`, and the labels that
   prove it shows what it's for (`expect`). A feature with no stop hasn't been checked.
2. **Change it**, at the shared component when siblings share the fault.
3. **Run the tour.** `bun test tests/tour.test.ts`. While iterating, `TOUR_HS=<url>` (from
   `bun tests/tour/world.ts`) reuses a seeded server, and `TOUR_ONLY=<stop>` narrows it. Run the
   whole tour before calling it done. It fails on:
   - anything a stop should show that isn't there (the feature doesn't work)
   - layout: cut off by the screen's edge, overlapping siblings, text clipped without an ellipsis
   - the system's accessibility audit (clipped text, hit regions, missing labels)
   - a sheet whose content starts at a different distance from its top than the other sheets'
4. **Have the critic look.** `bun tests/tour/critic.ts` gives each stop's screenshots (light,
   dark, the largest text) to a fresh Claude briefed with `tests/tour/critic.md`: what's been
   sent back before. Fix what it calls broken or wrong. When it's mistaken, add the case to
   critic.md rather than arguing past it. The builder's own opinion of its work doesn't count.
5. **Look yourself**, at full size, at `tests/.tour/index.html`: every stop, side by side.
6. **Report from the evidence.** Say what the tour and the critic found and what you changed;
   anything not on the tour is "not checked", never "done". Link the contact sheet.

`tests/tour/accepted.json` holds findings that were looked at and are right as they are, each
with why. Nothing goes there to make a run pass.

`.claude/hooks/tour-gate.sh` stops a turn from ending when screens changed after the tour last ran.

## Taste

When a change is a matter of taste (a colour, a spacing, which of two layouts), show the options
side by side and let the owner pick, one decision at a time.
