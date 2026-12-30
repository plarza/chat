//! The engine for C: `ios/build/ChatEngine.xcframework`, one dynamic framework for the app and its notification extension, on a phone and in
//! the simulator, and `ios/build/mac/libchat_engine.dylib` for the tests. sdk/include/chat_engine.h is all there is to import.

use std::fmt::Write;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

use anyhow::{Context, Result, bail};

/// What the app supports.
const OS: &str = "27.0";
const NAME: &str = "ChatEngine";
const ID: &str = "network.aza.chat.engine";
const HEADER: &str = "chat_engine.h";

struct Slice {
    name: &'static str,
    triple: &'static str,
    folder: &'static str,
    /// Of a framework: what its Info.plist calls the platform, and which variant of iOS that is.
    framework: Option<(&'static str, Option<&'static str>)>,
}

const SLICES: [Slice; 3] = [
    Slice { name: "phone", triple: "aarch64-apple-ios", folder: "ios-arm64", framework: Some(("iPhoneOS", None)) },
    Slice { name: "sim", triple: "aarch64-apple-ios-sim", folder: "ios-arm64-simulator", framework: Some(("iPhoneSimulator", Some("simulator"))) },
    Slice { name: "mac", triple: "aarch64-apple-darwin", folder: "macos-arm64", framework: None },
];

/// As aza-build compiles every app's crates, word for word: what one app compiled, the others needn't.
const PROFILE: &str = "[profile.release]\nopt-level = 3\ncodegen-units = 1\ndebug = false\nstrip = \"debuginfo\"\n";

pub fn build(args: &[String]) -> Result<()> {
    let mut only: Vec<&str> = vec![];
    let mut rest = args.iter();
    while let Some(a) = rest.next() {
        match (a.as_str(), rest.next()) {
            ("--only", Some(name)) if SLICES.iter().any(|s| s.name == name) => only.push(name),
            _ => bail!("usage: cargo xtask apple [--only phone|sim|mac]…"),
        }
    }
    let sdk = Path::new(env!("CARGO_MANIFEST_DIR")).parent().context("sdk/")?;
    let ios = sdk.parent().context("the repository")?.join("ios/build");
    let target = std::env::var_os("CARGO_TARGET_DIR").map_or_else(|| sdk.join("target"), PathBuf::from);
    let slices: Vec<_> = SLICES.iter().filter(|s| only.is_empty() || only.contains(&s.name)).collect();

    let profile = target.join("chat-engine/profile.toml");
    fs::create_dir_all(profile.parent().context("a folder")?)?;
    fs::write(&profile, PROFILE)?;
    let mut c = fresh("cargo");
    c.current_dir(sdk).args(["build", "--locked", "--lib", "--package", "chat-core", "--profile", "release"]);
    c.arg("--config").arg(&profile).arg("--target-dir").arg(&target);
    c.envs([("IPHONEOS_DEPLOYMENT_TARGET", OS), ("MACOSX_DEPLOYMENT_TARGET", OS), ("ZERO_AR_DATE", "1"), ("CARGO_PROFILE_RELEASE_LTO", "false")]);
    // Keeps this machine's folders, and so its user's name, out of the library.
    let home = std::env::home_dir().context("a home folder")?;
    for s in &slices {
        c.args(["--target", s.triple]).arg("--config").arg(format!("target.{}.rustflags=[{:?}]", s.triple, format!("--remap-path-prefix={}=~", home.display())));
    }
    run(&mut c)?;

    for s in &slices {
        let built = target.join(s.triple).join("release/libchat_core.dylib");
        whole(&built, &sdk.join("include").join(HEADER))?;
        let size = if s.framework.is_some() { framework(s, &built, sdk, &target)? } else { library(&built, &target, &ios)? };
        eprintln!("{}: {:.2} MB", s.name, size as f64 / 1048576.0);
    }
    if slices.iter().any(|s| s.framework.is_some()) {
        let made = made(&target);
        put(&made.join("Info.plist"), plist(&made)?.as_bytes())?;
        fs::create_dir_all(&ios)?;
        swap(&made, &ios.join(format!("{NAME}.xcframework")))?;
    }
    Ok(())
}

/// Where the framework is put together, and stays: a slice that is built alone joins the others.
fn made(target: &Path) -> PathBuf {
    target.join(format!("chat-engine/{NAME}.xcframework"))
}

/// Puts a copy of it where it's used, whole and in one move: whoever builds with the old one meanwhile sees all of that or all of this.
fn swap(from: &Path, to: &Path) -> Result<()> {
    unsafe extern "C" {
        fn renamex_np(from: *const std::ffi::c_char, to: *const std::ffi::c_char, flags: u32) -> i32;
    }
    const RENAME_SWAP: u32 = 2;
    let new = to.with_extension("new");
    let _ = fs::remove_dir_all(&new);
    // Clones on APFS: neither time nor room.
    run(Command::new("cp").arg("-Rcp").arg(from).arg(&new))?;
    let c = |p: &Path| std::ffi::CString::new(p.as_os_str().as_encoded_bytes());
    let (a, b) = (c(&new)?, c(to)?);
    // SAFETY: two paths that end in a 0.
    if unsafe { renamex_np(a.as_ptr(), b.as_ptr(), RENAME_SWAP) } == 0 {
        return Ok(fs::remove_dir_all(&new)?);
    }
    // There was none.
    fs::rename(&new, to).with_context(|| format!("writing {}", to.display()))
}

/// Whatever the header declares is in the library.
fn whole(library: &Path, header: &Path) -> Result<()> {
    let out = Command::new("nm").arg("-gU").arg(library).output().context("running nm")?;
    let has: std::collections::HashSet<String> = String::from_utf8_lossy(&out.stdout).lines().filter_map(|l| l.split(" _").nth(1).map(str::to_owned)).collect();
    let text = fs::read_to_string(header)?;
    let declared = text.lines().filter_map(|l| l.split("//").next()).flat_map(|l| l.match_indices("chat_").map(move |(i, _)| &l[i..]));
    let missing: std::collections::BTreeSet<&str> = declared
        .filter_map(|l| l.split_once('(').map(|(name, _)| name))
        .filter(|n| n.bytes().all(|b| b.is_ascii_lowercase() || b == b'_') && !has.contains(*n))
        .collect();
    if !missing.is_empty() {
        bail!("{HEADER} declares what sdk/src/capi.rs hasn't got: {missing:?}");
    }
    Ok(())
}

/// A program as started from a shell: `cargo xtask` names its own toolchain and compiler to what it starts, and under Forge puts the
/// toolchain's `cargo` before Forge on the PATH.
fn fresh(program: &str) -> Command {
    const INHERITED: [&str; 11] = [
        "CARGO", "CARGO_ENCODED_RUSTFLAGS", "DYLD_FALLBACK_LIBRARY_PATH", "FORGE_SHIM", "RUSTC", "RUSTC_BOOTSTRAP", "RUSTC_WORKSPACE_WRAPPER",
        "RUSTC_WRAPPER", "RUSTDOC", "RUSTFLAGS", "RUSTUP_TOOLCHAIN",
    ];
    let mut c = Command::new(program);
    for (k, _) in std::env::vars_os() {
        let name = k.to_string_lossy();
        if INHERITED.contains(&name.as_ref()) || ["CARGO_PKG_", "CARGO_MANIFEST_", "CARGO_PROFILE_", "__FORGE_"].iter().any(|p| name.starts_with(p)) {
            c.env_remove(&k);
        }
    }
    let own = std::env::var_os("CARGO").and_then(|c| Some(Path::new(&c).parent()?.to_path_buf()));
    let compilers = std::env::var_os("__FORGE_NATIVE_WRAPPERS").map(PathBuf::from);
    if let Some(path) = std::env::var_os("PATH") {
        let rest: Vec<_> = std::env::split_paths(&path).filter(|p| Some(p) != own.as_ref() && Some(p) != compilers.as_ref()).collect();
        if rest.iter().any(|p| p.join("cargo").exists())
            && let Ok(path) = std::env::join_paths(rest)
        {
            c.env("PATH", path);
        }
    }
    c
}

fn run(c: &mut Command) -> Result<()> {
    let s = c.status().with_context(|| format!("running {:?}", c.get_program()))?;
    if !s.success() {
        bail!("{:?}: {s}", c.get_program());
    }
    Ok(())
}

fn quiet(program: &str, args: &[&str], on: &Path) -> Result<()> {
    run(Command::new(program).args(args).arg(on).stderr(Stdio::null()))
}

/// Writes only what is another, so that Xcode needn't sign and copy it again.
fn put(to: &Path, bytes: &[u8]) -> Result<()> {
    if fs::read(to).is_ok_and(|old| old == bytes) {
        return Ok(());
    }
    fs::create_dir_all(to.parent().context("a folder")?)?;
    // Beside it first: whoever runs the old one keeps it whole.
    let new = to.with_extension("new");
    fs::write(&new, bytes)?;
    fs::rename(&new, to).with_context(|| format!("writing {}", to.display()))
}

/// The library under the name it's looked for by, without what only a debugger reads, signed again after that.
fn finished(built: &Path, work: &Path, name: &str) -> Result<Vec<u8>> {
    fs::copy(built, work).with_context(|| format!("copying {}", built.display()))?;
    quiet("strip", &["-x", "-S", "-D"], work)?;
    quiet("install_name_tool", &["-id", name], work)?;
    // The app's build signs it once more, and keeps the identifier: App Store Connect refuses any but the Info.plist's.
    quiet("codesign", &["--force", "--sign", "-", "--identifier", ID], work)?;
    Ok(fs::read(work)?)
}

fn library(built: &Path, target: &Path, ios: &Path) -> Result<usize> {
    let at = target.join("chat-engine/mac");
    fs::create_dir_all(&at)?;
    // Not stripped: whoever tests wants to read where it stood.
    let work = at.join("libchat_engine.dylib");
    fs::copy(built, &work)?;
    quiet("install_name_tool", &["-id", "@rpath/libchat_engine.dylib"], &work)?;
    quiet("codesign", &["--force", "--sign", "-", "--identifier", ID], &work)?;
    let bytes = fs::read(&work)?;
    put(&ios.join("mac/libchat_engine.dylib"), &bytes)?;
    Ok(bytes.len())
}

fn framework(s: &Slice, built: &Path, sdk: &Path, target: &Path) -> Result<usize> {
    let work = target.join("chat-engine/work").join(s.folder);
    let symbols = work.join("dSYM");
    fs::create_dir_all(&work)?;
    let raw = work.join(NAME);
    fs::copy(built, &raw)?;
    // The functions' names, for reports of crashes.
    run(Command::new("dsymutil").arg(&raw).arg("-o").arg(&symbols).stderr(Stdio::null()))?;
    let binary = finished(built, &raw, &format!("@rpath/{NAME}.framework/{NAME}"))?;

    let out = made(target).join(s.folder);
    let at = out.join(format!("{NAME}.framework"));
    put(&at.join(NAME), &binary)?;
    put(&at.join("Headers").join(HEADER), &fs::read(sdk.join("include").join(HEADER))?)?;
    put(&at.join("Modules/module.modulemap"), format!("framework module {NAME} {{\n  header \"{HEADER}\"\n  export *\n}}\n").as_bytes())?;
    put(&at.join("Info.plist"), about(s).as_bytes())?;
    let dsym = out.join(format!("dSYMs/{NAME}.framework.dSYM/Contents"));
    put(&dsym.join("Info.plist"), &fs::read(symbols.join("Contents/Info.plist"))?)?;
    put(&dsym.join("Resources/DWARF").join(NAME), &fs::read(symbols.join("Contents/Resources/DWARF").join(NAME))?)?;
    use std::os::unix::fs::PermissionsExt;
    fs::set_permissions(at.join(NAME), fs::Permissions::from_mode(0o755))?;
    Ok(binary.len())
}

const HEAD: &str = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist version=\"1.0\">\n<dict>\n";

fn about(s: &Slice) -> String {
    let platform = s.framework.map_or("", |f| f.0);
    let mut out = String::from(HEAD);
    for (k, v) in [
        ("CFBundleIdentifier", ID),
        ("CFBundleName", NAME),
        ("CFBundleExecutable", NAME),
        ("CFBundlePackageType", "FMWK"),
        ("CFBundleShortVersionString", "1.0"),
        ("CFBundleVersion", "1"),
        ("MinimumOSVersion", OS),
    ] {
        let _ = writeln!(out, "\t<key>{k}</key>\n\t<string>{v}</string>");
    }
    let _ = write!(out, "\t<key>CFBundleSupportedPlatforms</key>\n\t<array>\n\t\t<string>{platform}</string>\n\t</array>\n</dict>\n</plist>\n");
    out
}

/// What `xcodebuild -create-xcframework` writes, of the slices that are there: one built alone leaves the other as it was.
fn plist(made: &Path) -> Result<String> {
    let mut out = format!("{HEAD}\t<key>AvailableLibraries</key>\n\t<array>\n");
    for s in &SLICES {
        let Some((_, variant)) = s.framework else { continue };
        if !made.join(format!("{}/{NAME}.framework/{NAME}", s.folder)).exists() {
            continue;
        }
        let variant = variant.map_or(String::new(), |v| format!("\t\t\t<key>SupportedPlatformVariant</key>\n\t\t\t<string>{v}</string>\n"));
        let _ = write!(
            out,
            "\t\t<dict>\n\t\t\t<key>BinaryPath</key>\n\t\t\t<string>{NAME}.framework/{NAME}</string>\n\t\t\t<key>DebugSymbolsPath</key>\n\t\t\t<string>dSYMs</string>\n\t\t\t<key>LibraryIdentifier</key>\n\t\t\t<string>{}</string>\n\t\t\t<key>LibraryPath</key>\n\t\t\t<string>{NAME}.framework</string>\n\t\t\t<key>SupportedArchitectures</key>\n\t\t\t<array>\n\t\t\t\t<string>arm64</string>\n\t\t\t</array>\n\t\t\t<key>SupportedPlatform</key>\n\t\t\t<string>ios</string>\n{variant}\t\t</dict>\n",
            s.folder
        );
    }
    out.push_str("\t</array>\n\t<key>CFBundlePackageType</key>\n\t<string>XFWK</string>\n\t<key>XCFrameworkFormatVersion</key>\n\t<string>1.0</string>\n</dict>\n</plist>\n");
    Ok(out)
}
