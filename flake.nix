{
  description = "Chat: a Matrix web client, built to static files";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.11";
    bun2nix = {
      url = "github:nix-community/bun2nix/2.1.2";
      inputs.nixpkgs.follows = "nixpkgs";
    };
    rust-overlay = {
      url = "github:oxalica/rust-overlay";
      inputs.nixpkgs.follows = "nixpkgs";
    };
  };

  outputs =
    {
      self,
      nixpkgs,
      bun2nix,
      rust-overlay,
    }:
    {
      packages = nixpkgs.lib.genAttrs [ "x86_64-linux" "aarch64-linux" ] (
        system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          inherit (pkgs) lib;
          # The gateway's toolchain (push/rust-toolchain.toml): newer than nixpkgs' own.
          toolchain = (rust-overlay.lib.mkRustBin { } pkgs).stable."1.100.1".minimal;
          platform = pkgs.makeRustPlatform {
            cargo = toolchain;
            rustc = toolchain;
          };
          bun = pkgs.callPackage ./nix/bun.nix { };
          bunDeps = bun2nix.packages.${system}.default.fetchBunDeps { bunNix = ./bun.nix; };
          # The large files' compressed copies, made ahead of the site: the SDK's wasm and
          # Element Call's change only when they're upgraded, so this is built once per upgrade
          # and every other build reuses it (scripts/precompress.mjs).
          precompressed = pkgs.stdenv.mkDerivation {
            pname = "chat-precompressed";
            version = "1";
            src = lib.fileset.toSource {
              root = ./.;
              fileset = lib.fileset.unions [
                ./package.json
                ./bun.lock
                ./scripts/precompress.mjs
                ./src/lib/core
              ];
            };
            nativeBuildInputs = [
              bun
              bun2nix.packages.${system}.default.hook
            ];
            inherit bunDeps;
            buildPhase = ''
              runHook preBuild
              bun scripts/precompress.mjs --seed $out src/lib/core node_modules/@element-hq/element-call-embedded/dist
              runHook postBuild
            '';
            dontInstall = true;
          };
          # Our own libraries at the commits deps.lock pins, as deps.sh lays them out.
          deps = pkgs.runCommand "chat-deps" { } (
            lib.concatMapStrings (
              line:
              let
                p = lib.splitString " " line;
                from = builtins.fetchGit {
                  url = "https://git.aza.network/aza/${builtins.head p}";
                  rev = builtins.elemAt p 1;
                  allRefs = true;
                };
              in
              "mkdir -p $out/${builtins.head p}; cp -r --no-preserve=mode ${from}/. $out/${builtins.head p}/\n"
            ) (lib.filter (l: l != "") (lib.splitString "\n" (builtins.readFile ./deps.lock)))
          );
          # The C app for Chrome (web/make.sh): built anew only when the C is another.
          c = pkgs.stdenv.mkDerivation {
            pname = "chat-c";
            version = "1";
            src = lib.fileset.toSource {
              root = ./.;
              fileset = lib.fileset.unions [
                ./ios/core
                ./ios/ui
                ./ios/host
                ./web
                ./sdk/include
              ];
            };
            nativeBuildInputs = [ pkgs.zig ];
            dontConfigure = true;
            postPatch = "ln -s ${deps} .deps";
            buildPhase = ''
              export ZIG_GLOBAL_CACHE_DIR=$TMPDIR/zig ZIG_LOCAL_CACHE_DIR=$TMPDIR/zig
              patchShebangs web
              ONLY_C=1 web/make.sh
            '';
            installPhase = "cp web/build/page.wasm $out";
            dontFixup = true;
          };
          site =
            { homeserver ? "matrix.org" }:
            pkgs.stdenv.mkDerivation {
              pname = "chat";
              version = self.shortRev or self.dirtyShortRev or "dev";
              # The engine's wasm and bindings are committed (src/lib/core): building them takes
              # a Rust toolchain (`cargo xtask web` in sdk/), so it isn't done here.
              src = lib.fileset.toSource {
                root = ./.;
                fileset = lib.fileset.difference ./. (
                  lib.fileset.unions [
                    (lib.fileset.maybeMissing ./node_modules)
                    (lib.fileset.maybeMissing ./build)
                    (lib.fileset.maybeMissing ./.svelte-kit)
                    ./sdk
                    (lib.fileset.maybeMissing ./static/element-call)
                    # The push gateway is its own package, below.
                    ./push
                  ]
                );
              };
              nativeBuildInputs = [
                bun
                # SvelteKit uses TypeScript 7's synchronous API, which needs Node's pipe handles.
                pkgs.nodejs_26
                bun2nix.packages.${system}.default.hook
              ];
              inherit bunDeps;
              PRECOMPRESS_CACHE = "${precompressed}";
              # The large files that didn't change become links into it.
              PRECOMPRESS_LINK = "1";
              # Vite's bundler (rolldown) and Tailwind are prebuilt native modules that need
              # libstdc++ and libgcc_s.
              LD_LIBRARY_PATH = lib.makeLibraryPath [ pkgs.stdenv.cc.cc.lib ];
              # The server the sign-in screen suggests.
              VITE_HOMESERVER = homeserver;
              postPatch = "ln -s ${deps} .deps";
              buildPhase = ''
                runHook preBuild
                node node_modules/.bin/vite build
                patchShebangs web
                mkdir -p web/build && cp --no-preserve=mode ${c} web/build/page.wasm
                web/site.sh build
                # Its own step: under Bun, a command chained after vite can start before the
                # adapter has written build/.
                bun run compress
                runHook postBuild
              '';
              installPhase = ''
                runHook preInstall
                cp -R build $out
                runHook postInstall
              '';
              # Static files: nothing to patch or strip, and scanning 100 MB for it is slow.
              dontFixup = true;
            };
        in
        {
          # What `bun run build` writes to build/: a directory any file server can serve, with
          # every route falling back to index.html. Dependencies come from bun.nix, which must
          # say what bun.lock says: `bun run nix:lock` after changing them.
          default = lib.makeOverridable site { };
          inherit c;
          # The push gateway (push/): the homeserver's notifications, on to Apple.
          push = platform.buildRustPackage {
            pname = "chat-push";
            version = self.shortRev or self.dirtyShortRev or "dev";
            src = ./push;
            cargoLock.lockFile = ./push/Cargo.lock;
            postUnpack = "ln -s ${deps} .deps";
            # nixpkgs asks for the system's AWS-LC, which isn't there: the one in the lock file is built.
            preBuild = "unset AWS_LC_SYS_USE_SYSTEM";
            meta.mainProgram = "chat-push";
          };
        }
      );
      # What nixbot builds on every push (ci.aza.network): the site and the push gateway as
      # production runs them, and the type check.
      checks.x86_64-linux =
        let
          built = self.packages.x86_64-linux;
        in
        {
          inherit (built) default push;
          check = built.default.overrideAttrs {
            pname = "chat-check";
            buildPhase = ''
              runHook preBuild
              node node_modules/.bin/svelte-kit sync
              node node_modules/.bin/svelte-check --tsgo --tsconfig ./tsconfig.json
              runHook postBuild
            '';
            installPhase = "touch $out";
            dontFixup = true;
          };
        };
    };
}
