//! `cargo xtask apple` (the framework for the iPhone, ios/build/ChatEngine.xcframework, and the library the tests on a Mac load) and
//! `cargo xtask web` (src/lib/core), which is aza-build's.
use std::process::ExitCode;

use aza_build::{App, Web};

mod apple;

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.first().is_some_and(|a| a == "apple") {
        return match apple::build(&args[1..]) {
            Ok(()) => ExitCode::SUCCESS,
            Err(e) => {
                eprintln!("error: {e:#}");
                ExitCode::FAILURE
            }
        };
    }
    App { package: "chat-core", apple: None, web: Some(Web { out: "../src/lib/core", ..Web::default() }) }.run()
}
