//! Builds the engine (the `chat-sdk` crate beside this one) for where it runs.
//!
//!   cargo xtask web [--dev]   the browser: wasm, its JavaScript glue, then wasm-opt, into
//!                             src/lib/engine (committed, so building the site needs no Rust)
//!   cargo xtask ios [--dev]   the iPhone and its simulator: a Swift package the app links,
//!                             ios/build/ChatEngine (ChatEngine.swift over ChatEngineFFI.xcframework),
//!                             then the Xcode project (xcodegen), which needs the package there
//!
//! wasm-bindgen and uniffi run here as libraries, at the versions Cargo.lock pins, so neither
//! has a command-line tool to install or keep in step. `--dev` is the quicker build to work with.
//!
//! The browser's build compiles SQLite (SQLCipher) to wasm with the system's clang, and archives
//! it with LLVM's `ar` (Apple's can't index wasm objects): the `llvm-tools` of the Rust in use,
//! fetched once into target/ when it isn't installed.

use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

use anyhow::{Context, Result, bail};
use camino::Utf8PathBuf;

const IOS: [&str; 2] = ["aarch64-apple-ios", "aarch64-apple-ios-sim"];

fn main() -> Result<()> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let dev = args.iter().any(|a| a == "--dev");
    match args.first().map(String::as_str) {
        Some("web") => web(dev),
        Some("ios") => ios(dev),
        _ => bail!("usage: cargo xtask <web|ios> [--dev]"),
    }
}

/// The engine crate's folder, and the repository's.
fn roots() -> (PathBuf, PathBuf) {
    let sdk = Path::new(env!("CARGO_MANIFEST_DIR")).parent().expect("sdk/").to_path_buf();
    let root = sdk.parent().expect("the repository").to_path_buf();
    (sdk, root)
}

fn profile(dev: bool) -> (&'static str, &'static str) {
    if dev { ("dev", "debug") } else { ("release", "release") }
}

fn run(cmd: &mut Command) -> Result<()> {
    let status = cmd.status().with_context(|| format!("running {cmd:?}"))?;
    if !status.success() {
        bail!("{cmd:?} failed: {status}");
    }
    Ok(())
}

/// `cargo build` of the engine's library, for every target at once (Cargo schedules them
/// together, so the second doesn't wait for the first).
fn cargo_build(sdk: &Path, dev: bool, targets: &[&str], env: &[(&str, &str)]) -> Result<()> {
    let mut c = Command::new(std::env::var("CARGO").unwrap_or_else(|_| "cargo".into()));
    c.current_dir(sdk).args(["build", "--package", "chat-sdk", "--lib", "--profile", profile(dev).0]);
    for t in targets {
        c.args(["--target", t]);
    }
    for (k, v) in env {
        c.env(k, v);
    }
    eprintln!("==> cargo build {} ({})", targets.join(" "), profile(dev).0);
    run(&mut c)
}

/// LLVM's `ar`: on the PATH, in the Rust toolchain's `llvm-tools`, or fetched for it.
fn llvm_ar(sdk: &Path) -> Result<PathBuf> {
    if Command::new("llvm-ar").arg("--version").output().is_ok_and(|o| o.status.success()) {
        return Ok("llvm-ar".into());
    }
    let rustc = |args: &[&str]| -> Result<String> {
        let o = Command::new("rustc").current_dir(sdk).args(args).output().context("running rustc")?;
        Ok(String::from_utf8(o.stdout)?.trim().to_owned())
    };
    let vv = rustc(&["-vV"])?;
    let field = |name: &str| vv.lines().find_map(|l| l.strip_prefix(name)).map(str::trim).map(str::to_owned);
    let host = field("host:").context("rustc's host")?;
    let release = field("release:").context("rustc's release")?;
    let installed = PathBuf::from(rustc(&["--print", "sysroot"])?).join(format!("lib/rustlib/{host}/bin/llvm-ar"));
    if installed.exists() {
        return Ok(installed);
    }
    let name = format!("llvm-tools-{release}-{host}");
    let dir = sdk.join("target/llvm-tools");
    let ar = dir.join(&name).join(format!("llvm-tools-preview/lib/rustlib/{host}/bin/llvm-ar"));
    if !ar.exists() {
        fs::create_dir_all(&dir)?;
        eprintln!("==> fetching {name}");
        let tarball = dir.join(format!("{name}.tar.xz"));
        run(Command::new("curl").args(["-sfL", "-o"]).arg(&tarball).arg(format!("https://static.rust-lang.org/dist/{name}.tar.xz")))?;
        run(Command::new("tar").arg("-xf").arg(&tarball).arg("-C").arg(&dir))?;
        fs::remove_file(&tarball)?;
    }
    Ok(ar)
}

/// Generate under target so a failed build leaves the working client intact.
/// Cargo's lock ends when compilation does, before bindings and packaging start.
fn staging(sdk: &Path, name: &str) -> Result<(fs::File, PathBuf)> {
    let lock = fs::File::create(sdk.join(format!("target/{name}.lock")))?;
    lock.lock()?;
    let dir = sdk.join("target").join(name);
    if dir.exists() {
        fs::remove_dir_all(&dir)?;
    }
    Ok((lock, dir))
}

fn publish(generated: &Path, dest: &Path) -> Result<()> {
    if dest.exists() {
        fs::remove_dir_all(dest)?;
    }
    fs::rename(generated, dest)?;
    Ok(())
}

fn web(dev: bool) -> Result<()> {
    let (sdk, root) = roots();
    let (_lock, out) = staging(&sdk, "web-bindings")?;
    let ar = llvm_ar(&sdk)?;
    cargo_build(&sdk, dev, &["wasm32-unknown-unknown"], &[("AR_wasm32_unknown_unknown", ar.to_str().context("a UTF-8 path")?)])?;
    let wasm = sdk.join(format!("target/wasm32-unknown-unknown/{}/chat_sdk.wasm", profile(dev).1));

    eprintln!("==> wasm-bindgen");
    wasm_bindgen_cli_support::Bindgen::new()
        .input_path(&wasm)
        .web(true)?
        .typescript(true)
        .remove_name_section(true)
        .remove_producers_section(true)
        .out_name("engine")
        .generate(&out)?;

    let bin = out.join("engine_bg.wasm");
    if !dev {
        if Command::new("wasm-opt").arg("--version").output().is_ok() {
            eprintln!("==> wasm-opt");
            let tmp = out.join("engine_bg.wasm.tmp");
            run(Command::new("wasm-opt").args(["-O3", "--enable-simd", "--enable-bulk-memory", "--enable-nontrapping-float-to-int", "--enable-sign-ext", "--enable-mutable-globals", "--enable-reference-types", "--enable-multivalue"]).arg(&bin).arg("-o").arg(&tmp))?;
            fs::rename(&tmp, &bin)?;
        } else {
            eprintln!("==> no wasm-opt: the wasm ships as wasm-bindgen left it");
        }
    }
    // Generated code: not type-checked as the app's own. And for Vite, the wasm is a URL to fetch.
    for p in files(&out)? {
        if p.extension().is_some_and(|e| e == "js") {
            let mut js = fs::read_to_string(&p)?;
            js = js.replace("new URL('engine_bg.wasm', import.meta.url)", "new URL('./engine_bg.wasm', import.meta.url)");
            fs::write(&p, format!("// @ts-nocheck\n{js}"))?;
        }
    }
    publish(&out, &root.join("src/lib/engine"))
}

/// Every file under `dir`.
fn files(dir: &Path) -> Result<Vec<PathBuf>> {
    let mut out = Vec::new();
    for entry in fs::read_dir(dir)? {
        let p = entry?.path();
        if p.is_dir() {
            out.extend(files(&p)?);
        } else {
            out.push(p);
        }
    }
    Ok(out)
}

fn ios(dev: bool) -> Result<()> {
    let (sdk, root) = roots();
    let (_lock, generated) = staging(&sdk, "swift")?;
    let out = generated.join("ChatEngine");
    cargo_build(&sdk, dev, &IOS, &[("IPHONEOS_DEPLOYMENT_TARGET", "27.0")])?;
    let lib = |t: &str| sdk.join(format!("target/{t}/{}/libchat_sdk.a", profile(dev).1));

    eprintln!("==> Swift bindings");
    uniffi_bindgen::bindings::generate(uniffi_bindgen::bindings::GenerateOptions {
        languages: vec![uniffi_bindgen::bindings::TargetLanguage::Swift],
        // UniFFI sorts Mach-O sections by address before indexing them by
        // ordinal. Zero-fill sections in a release object can break that
        // ordering. Read the linked image's exports from the same build.
        // The XCFramework below still ships only static libraries.
        source: Utf8PathBuf::from_path_buf(lib(IOS[0]).with_extension("dylib")).map_err(|p| anyhow::anyhow!("not UTF-8: {}", p.display()))?,
        out_dir: Utf8PathBuf::from_path_buf(generated.clone()).map_err(|p| anyhow::anyhow!("not UTF-8: {}", p.display()))?,
        // The crate's own uniffi.toml names the module: `import ChatEngine`.
        config_override: None,
        crate_filter: Some("chat_sdk".into()),
        features: vec![],
        all_features: false,
        no_default_features: false,
        target: None,
        format: false,
        metadata_no_deps: false,
    })?;

    // The C side, as a module Swift imports: in a folder of its own name, as the app's other
    // libraries' module maps go in the same include folder.
    let headers = generated.join("headers");
    let module = headers.join("ChatEngineFFI");
    fs::create_dir_all(&module)?;
    fs::copy(generated.join("ChatEngineFFI.h"), module.join("ChatEngineFFI.h"))?;
    fs::copy(generated.join("ChatEngineFFI.modulemap"), module.join("module.modulemap"))?;

    eprintln!("==> xcframework");
    fs::create_dir_all(out.join("Sources/ChatEngine"))?;
    let mut x = Command::new("xcodebuild");
    x.arg("-create-xcframework");
    for t in IOS {
        x.arg("-library").arg(lib(t)).arg("-headers").arg(&headers);
    }
    x.arg("-output").arg(out.join("ChatEngineFFI.xcframework"));
    run(x.stdout(std::process::Stdio::null()))?;

    fs::copy(generated.join("ChatEngine.swift"), out.join("Sources/ChatEngine/ChatEngine.swift"))?;
    fs::write(
        out.join("Package.swift"),
        r#"// swift-tools-version: 6.0
// Made by `cargo xtask ios` (sdk/xtask): Chat's engine, for the app and its notification extension.
import PackageDescription

let package = Package(
    name: "ChatEngine",
    platforms: [.iOS("27.0")],
    products: [.library(name: "ChatEngine", targets: ["ChatEngine"])],
    targets: [
        .binaryTarget(name: "ChatEngineFFI", path: "ChatEngineFFI.xcframework"),
        .target(name: "ChatEngine", dependencies: ["ChatEngineFFI"], swiftSettings: [.swiftLanguageMode(.v5)]),
    ]
)
"#,
    )?;
    let dest = root.join("ios/build/ChatEngine");
    fs::create_dir_all(root.join("ios/build"))?;
    publish(&out, &dest)?;
    let size = fs::metadata(lib(IOS[0]))?.len();
    eprintln!("==> {:.0} MB engine library (device), into {}", size as f64 / 1048576.0, dest.display());

    eprintln!("==> xcodegen");
    run(Command::new("xcodegen").arg("generate").current_dir(root.join("ios")).stdout(std::process::Stdio::null()))?;
    Ok(())
}
