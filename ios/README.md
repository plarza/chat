# Chat for iPhone

[Chat](../README.md) on iPhone is C, drawn by [aza's engine](https://git.aza.network/aza/ui), over the same Rust as the web app.

| | |
|---|---|
| `core/` | What Chat knows and does: plain C, no screen in it. `chat.h` is all of it; `engine.c` talks to the Rust through `core/include/chat_engine.h` |
| `ui/` | What is seen. `ui.c` puts the screens together, `app.h` is what they share |
| `host/` | What only iOS can do, in Objective-C, behind `host.h`: the window, pickers, the camera, the Keychain, notifications, sharing |
| `Notifications/`, `Share/` | The two extensions |
| `tests/` | The same app on a Mac without a window, on a made-up account (`fake.c`) |

How it looks and moves, and why, is in [DESIGN.md](DESIGN.md): one set of rules for every screen.

## Getting around

- **Out of anything:** swipe right, or down. Menus, sheets and pages have no button for it.
- **In a chat:** swipe a message left to reply, and right anywhere to leave. Swipe left from the right
  edge to see when each message was sent. Pins are at the top left, search at the top right; the name opens
  the chat's details. Double-tap for a quick reaction, hold a message for all else.
- **In the list:** swipe a chat right to mark it read or unread, left to mute, and hold it for the rest.
  The pictures at the top are your spaces. Touch the chosen one again for all chats. Yours opens the settings.
- Search from the list or inside a chat. Tap a result to see the surrounding messages.
- Attach files with **+** or share them from another app. The share extension leaves the files
  in the app group. Chat adds them to the draft so you can send them with your text.
- Hold a notification to reply, react with the first of your reactions, or mark the chat as read,
  without opening the app. If it didn't work, another notification says so, and a reply that never
  got as far as the chat is in its draft.

## When the app closes

The app finishes outstanding work and closes its engine before suspension. iOS can terminate
a suspended app holding a lock on shared files (`0xdead10cc`). What is asked meanwhile waits
until the engine is open again.

The [push gateway](../push/src/main.rs) receives event IDs. The notification extension opens the
account, fetches the message, decrypts it and closes the store before returning the notification.
Only one process at a time may change the encryption keys: the app holds a lock (`engine.lock`)
while it's open, so the extension fetches new keys itself only when the app isn't there to. For the
same reason a reply from a notification runs in the app, in the background.

A token for notifications is good for one of Apple's two services. Which one hangs on how the app
was signed, not on how it was built: `scripts/deploy.sh` makes a release that is signed for
development. `host_push_sandbox` reads it from the app's profile.

Build the gateway from the project root with `nix build .#push`. Set `APNS_KEY_FILE`,
`APNS_KEY_ID` and `APNS_TEAM_ID` when running it.

## Develop

| Task | Command |
|---|---|
| The whole app on this Mac, without a phone or Xcode | `tests/build.sh` |
| Look at it: go somewhere, touch, film | `cd .. && ios/build/mac/chat run OUT 'light; tap general; shot chat'` |
| Every test, side by side, in a minute or two | `tests/all.sh` |
| Against a real homeserver, with real encryption | `tests/real.sh` |
| The host's own tests | `tests/host.sh` |
| Build and install on a simulator | `scripts/sim.sh` (`SIM=<udid>`) |
| The same on a made-up account, without the Rust | `SIM=<udid> tests/sim_fake.sh build` |
| The engine, after a change in `sdk/` | `cargo xtask apple` in `sdk/` (the scripts run it) |
| Themes after changing the web app's | `bun scripts/themes.ts` |
| Build for release and install on the iPhone | `scripts/deploy.sh` |

The engine's simulator library is Apple silicon only: build simulators with `ARCHS=arm64`.
