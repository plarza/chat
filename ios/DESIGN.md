# How Chat looks and moves

One set of rules for every screen. Numbers are points, on a phone 402 × 874. Where they come from Apple's own Messages they were measured, not guessed.

## Feel

Calm, native, exact: the elegance of Messages, not a copy of it, and nothing of Telegram's. A screen shows the one thing it is for; the rest is a touch away. If something can be left out, it is.

## Ground and depth

- **A conversation and the list** stand on the page's colour (`theme.main`). **Everything else** (settings, details, somebody, pickers) is a grouped page: ground `az_menu_ground` (light F2F2F7, dark black or, on a sheet, 1C1C1E), cards `az_menu_group` (light white, dark 1C1C1E, or 2C2C2E on a sheet) with corners of `CORNER`.
- **Edges.** What scrolls under a bar melts: `kit_melt` / `az_wash_out`, a straight wash of 80 to 100 with no line, and it is still there behind the glass. Never an opaque band with an end.
- **Glass** only for what floats over something that scrolls. Never glass on a card. It is the system's own: no colour of ours over it and no line round it.
- Nothing see-through lies on anything: pictures and letters are opaque.

## Lines

- Left edges are **16** (cards, pictures of the page, titles) and **32** (words in or over a card). Nothing in between.
- Rows 52, never less than 44 to touch. Separators from the words' left to the card's right less 16. Switches, values and chevrons end 16 from the card's edge.
- Corners: cards 26, tiles in them 12, small own emoji 6; what lies in a corner has that corner less its distance.
- Floating bars keep 28 from the sides and the foot, and 16 while there is a keyboard.

## Words

- The system's face at its normal width, everywhere. Titles 34 bold, title of a sheet 17 semibold in the middle, rows 17 regular, section words 13 semibold `theme.subtle`, small print 13. All of them through `sized()`, and the signs beside them grow too.
- Plain words. Say "chat", never "room"; "device", never "session"; "Everyone", never "@room"; no `:colons:`, no ids unless they tell two people apart. Buttons are verbs that say what happens ("Replace key", not "Confirm"). British-looking "any more" is written so.
- No last line of one word: wrap balanced.

## Colour

- The accent for what can be done and is meant to be done; one filled button on a page, a pill 50 high at its foot, 28 from the sides. **Red only where something is lost**, and only in the sheet that names the loss or as a quiet word leading to it. Signs in one colour, one weight, about 20 in a box of 28.

## Loss

What can't be undone asks once, in a sheet (`open_choices` / `ask_…`) that comes from somewhere else than the finger, says what is lost in words of 17, and whose button names the act.

## Movement

- Every spring is the engine's (`AZ_FEEL_*`, `feel.h`). No curve, delay or number of one's own.
- **Things come out of what was touched and go back into it** (`AzCard`, `lift.h`); a picture that is in both places is one picture that travels.
- **The way out is a finger**, to the right or down, anywhere. No menu, sheet or page has a ✕ or a button back; a sheet has a grabber.
- In a chat: to the left answers, to the right leaves, and from the right edge to the left shows the times.
- Under a finger all the way, caught at any moment, left at the finger's speed. Leaves past a quarter of the way or with a flick.
- Nothing crosses: what goes, fades where it stands, and what comes takes its place.
- One sign turns into another in place (+ turns 45° into ×), never two faded over each other half way.
- No letters where a picture is on the phone; no empty tiles; no spinner, no hourglass.
- With less motion asked for, it is simply there.
