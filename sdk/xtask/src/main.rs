//! `cargo xtask apple` (the Swift package in ios/Core/protocol) and `cargo xtask web`
//! (src/lib/core). What they do is aza-build's.
use aza_build::{App, Apple, Web};

fn main() -> std::process::ExitCode {
    App {
        package: "chat-core",
        // Shared: the notification extension opens messages with the app's own copy of the engine.
        apple: Some(Apple { out: "../ios/Core", mac: false, shared: true, ..Apple::default() }),
        web: Some(Web { out: "../src/lib/core", ..Web::default() }),
    }
    .run()
}
