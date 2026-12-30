# Chat for iPhone

[Chat](../README.md) on iPhone is C, drawn by [aza's engine](https://git.aza.network/aza/ui), over the same Rust as the web app.

| | |
|---|---|
| `core/` | What Chat knows and does: plain C, no screen in it. `chat.h` is all of it; `engine.c` talks to the Rust through `sdk/include/chat_engine.h` |
| `ui/` | What is seen. `ui.c` puts the screens together, `app.h` is what they share |
| `host/` | What only iOS can do, in Objective-C, behind `host.h`: the window, pickers, the camera, the Keychain, notifications, sharing |
| `notifications/`, `share/` | The two extensions |
| `tests/` | The same app on a Mac without a window, on a made-up account (`fake.c`) |

## Getting around

- Hold a chat to pin it or change its notifications. Swipe right to mark it read or unread,
  left to mute. Tap the selected space to return to all chats.
- Search from the list or inside a chat. Tap a result to see the surrounding messages.
- Swipe a message to reply. Double-tap for a quick reaction. Hold a reaction to see who sent it.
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
| The host's own tests | `tests/host.sh` |
| Build and install on a simulator | `scripts/sim.sh` (`SIM=<udid>`) |
| The same on a made-up account, without the Rust | `SIM=<udid> tests/sim_fake.sh build` |
| The engine, after a change in `sdk/` | `cargo xtask apple` in `sdk/` (the scripts run it) |
| Themes after changing the web app's | `bun scripts/themes.ts` |
| Build for release and install on the iPhone | `scripts/deploy.sh` |

The engine's simulator library is Apple silicon only: build simulators with `ARCHS=arm64`.
