{
  description = "Chat: a Matrix client for the web, built to static files, and its push gateway";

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
          # What makes WebAssembly: that is the same whichever machine did, so it is this one's own where that is known (`--impure`), and nothing is emulated.
          here = if builtins ? currentSystem then nixpkgs.legacyPackages.${builtins.currentSystem} else pkgs;
          # The gateway's toolchain (push/rust-toolchain.toml): newer than nixpkgs' own.
          toolchain = (rust-overlay.lib.mkRustBin { } pkgs).stable."1.100.1".minimal;
          platform = pkgs.makeRustPlatform {
            cargo = toolchain;
            rustc = toolchain;
          };
          bun = pkgs.callPackage ./nix/bun.nix { };
          bunDeps = bun2nix.packages.${system}.default.fetchBunDeps { bunNix = ./bun.nix; };
          # Element Call's compressed copies, made ahead of the site: they change only when it is
          # upgraded, so every other build reuses them (scripts/precompress.mjs).
          precompressed = pkgs.stdenv.mkDerivation {
            pname = "chat-precompressed";
            version = "2";
            src = lib.fileset.toSource {
              root = ./.;
              fileset = lib.fileset.unions [
                ./package.json
                ./bun.lock
                ./scripts/precompress.mjs
              ];
            };
            nativeBuildInputs = [
              bun
              bun2nix.packages.${system}.default.hook
            ];
            inherit bunDeps;
            buildPhase = ''
              runHook preBuild
              bun scripts/precompress.mjs --seed $out node_modules/@element-hq/element-call-embedded/dist
              runHook postBuild
            '';
            dontInstall = true;
          };
          # The two libraries in C that aren't ours, by what their packages hash to, as deps.sh has them.
          outer =
            package: version: sha256:
            here.runCommand package { } ''
              mkdir $out && tar -xzf ${
                here.fetchurl {
                  url = "https://static.crates.io/crates/${package}/${package}-${version}.crate";
                  name = "${package}.tar.gz";
                  inherit sha256;
                }
              } --strip-components 1 -C $out
            '';
          # Our own libraries at the commits deps.lock pins, as deps.sh lays them out.
          ours = map (
            line:
            let
              p = lib.splitString " " line;
            in
            {
              name = builtins.head p;
              from = builtins.fetchGit {
                url = "https://git.aza.network/aza/${builtins.head p}";
                rev = builtins.elemAt p 1;
                allRefs = true;
              };
            }
          ) (lib.filter (l: l != "") (lib.splitString "\n" (builtins.readFile ./deps.lock)));
          sqlcipher = outer "sqlcipher-src" "420.0.0+sqlcipher-4.20.0-sqlite-3.54.1-libtomcrypt-1.18.2" "fd6b5280ed2593d07b2816ec531821c15c306903bcca224716f1fbcc2bbfedfe";
          zstd = outer "zstd-sys" "2.2.1+zstd.1.6.0" "f2942abde77c8e89708627091e1001f664c8f50e4979ca99d0d30a4ee5f40127";
          deps = pkgs.runCommand "chat-deps" { } (
            lib.concatMapStrings (
              o: "mkdir -p $out/${o.name}; cp -r --no-preserve=mode ${o.from}/. $out/${o.name}/\n"
            ) ours
            + "ln -s ${sqlcipher} $out/sqlcipher; ln -s ${zstd} $out/zstd\n"
          );
          # Only the C of them, by what is in it: another shader or script of theirs compiles nothing anew.
          depsC = here.runCommand "chat-deps-c" { } (
            lib.concatMapStrings (
              o:
              let
                at = if o.name == "ui" then "engine" else "c";
              in
              "mkdir -p $out/${o.name}; ln -s ${
                builtins.path {
                  name = "${o.name}-c";
                  path = "${o.from}/${at}";
                  filter =
                    path: type:
                    type == "directory" || lib.any (e: lib.hasSuffix e path) [ ".c" ".h" ".inc" ] || lib.hasInfix "/ftlc/" path;
                }
              } $out/${o.name}/${at}\n"
            ) ours
            + "ln -s ${sqlcipher} $out/sqlcipher; ln -s ${zstd} $out/zstd\n"
          );
          # The compiler of the app and its engine, as ui's engine/ftlc/get.sh has it: its version and sums are read from there.
          ftlc =
            let
              at = builtins.path {
                name = "ftlc-ours";
                path = "${(lib.findFirst (o: o.name == "ui") null ours).from}/engine/ftlc";
              };
              get = builtins.readFile "${at}/get.sh";
              find = pattern: builtins.head (builtins.match ".*${pattern}.*" (lib.replaceStrings [ "\n" ] [ " " ] get));
              version = find "V=([0-9.]+)";
              host = if here.stdenv.hostPlatform.isAarch64 then "a64-linux" else "x64-linux";
              have =
                name: sha256:
                here.fetchurl {
                  url = "https://github.com/rysana-os/ftlc/releases/download/${version}/${name}";
                  inherit sha256;
                };
            in
            here.runCommand "ftlc-${version}" { } ''
              cp ${have "ftlc-${host}" (find "host=${host} is=([0-9a-f]+)")} release && chmod +x release
              mkdir src && tar -xzf ${have "ftlc-${version}-src.tar.gz" (find "-src.tar.gz\" ([0-9a-f]+)")} -C src --strip-components 1
              sh ${at}/build.sh $PWD/release $PWD/src $out
            '';
          # The app and its engine for Chrome (web/make.sh): built anew only when the C is another.
          c = here.stdenv.mkDerivation {
            pname = "chat-c";
            version = "1";
            src = lib.fileset.toSource {
              root = ./.;
              fileset = lib.fileset.unions [
                ./ios/core
                ./ios/ui
                ./ios/host
                ./web
                ./core
                ./deps.sh
              ];
            };
            FTLC = "${ftlc}";
            dontConfigure = true;
            postPatch = "ln -s ${depsC} .deps";
            buildPhase = ''
              patchShebangs web deps.sh
              mkdir -p web/build
              ONLY_C=1 web/make.sh
            '';
            installPhase = "mkdir $out && cp web/build/page.wasm web/build/core.wasm $out/";
            dontFixup = true;
          };
          site =
            { homeserver ? null }: # what the sign-in suggests is in the app (ios/ui/sign.c)
            pkgs.stdenv.mkDerivation {
              pname = "chat";
              version = self.shortRev or self.dirtyShortRev or "dev";
              src = lib.fileset.toSource {
                root = ./.;
                fileset = lib.fileset.difference ./. (
                  lib.fileset.unions [
                    (lib.fileset.maybeMissing ./node_modules)
                    (lib.fileset.maybeMissing ./build)
                    # The push gateway is its own package, below.
                    ./push
                  ]
                );
              };
              nativeBuildInputs = [
                bun
                bun2nix.packages.${system}.default.hook
              ];
              inherit bunDeps;
              PRECOMPRESS_CACHE = "${precompressed}";
              # The large files that didn't change become links into it.
              PRECOMPRESS_LINK = "1";
              postPatch = "ln -s ${deps} .deps";
              buildPhase = ''
                runHook preBuild
                patchShebangs web deps.sh
                mkdir -p web/build && cp --no-preserve=mode ${c}/*.wasm web/build/
                web/site.sh build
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
          # every address falling back to index.html. Dependencies come from bun.nix, which must
          # say what bun.lock says: `bun run nix:lock` after changing them.
          default = lib.makeOverridable site { };
          inherit c ftlc;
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
      # What web/release.sh needs, for a release that compiles only what changed.
      devShells = nixpkgs.lib.genAttrs [ "x86_64-linux" "aarch64-linux" ] (
        system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
        in
        {
          release = pkgs.mkShellNoCC {
            packages = [
              pkgs.git
              pkgs.curl
              (pkgs.callPackage ./nix/bun.nix { })
            ];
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
              ${nixpkgs.legacyPackages.x86_64-linux.nodejs_26}/bin/node node_modules/.bin/tsc --noEmit
              runHook postBuild
            '';
            installPhase = "touch $out";
            dontFixup = true;
          };
        };
    };
}
