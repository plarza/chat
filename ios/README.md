# Chat for iPhone

[Chat](../README.md) uses SwiftUI on iPhone. The app and its notification extension share
one encrypted store. The key lives in the Keychain.

## Getting around

- Hold a chat to pin it or change its notifications. Swipe right to mark it read or unread,
  left to mute. Tap the selected space to return to all chats.
- Search from the list or inside a chat. Tap a result to see the surrounding messages.
- Swipe a message to reply. Double-tap for a quick reaction. Hold a reaction to see who sent it.
- Attach files with **+** or share them from another app. The share extension leaves the files
  in the app group. Chat adds them to the draft so you can send them with your text.

## When the app closes

The app finishes outstanding work and closes its engine before suspension. iOS can terminate
a suspended app holding a lock on shared files (`0xdead10cc`). Work that resumes with the app
waits for `Session.awake()`.

The [push gateway](../push/src/main.rs) receives event IDs. The notification extension opens the
account, fetches the message, decrypts it and closes the store before returning the notification.
Only one process at a time may change the encryption keys: the app holds a lock (`engine.lock`)
while it's open, so the extension fetches new keys itself only when the app isn't there to.

Build the gateway from the project root with `nix build .#push`. Set `APNS_KEY_FILE`,
`APNS_KEY_ID` and `APNS_TEAM_ID` when running it.

## Develop

| Task | Command |
|---|---|
| Build and install on a simulator | `scripts/sim.sh` (`SIM=<udid>`) |
| The engine, after a change in `sdk/` | `cargo xtask apple --dev` in `sdk/` (the scripts run it) |
| Themes after changing the web app's | `bun scripts/themes.ts` |
| Build for release and install on the iPhone | `scripts/deploy.sh` |

The engine's simulator library is Apple silicon only: build simulators with `ARCHS=arm64`.
