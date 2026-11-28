{
  description = "Chat: a Matrix web client, built to static files";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.05";
    bun2nix = {
      url = "github:nix-community/bun2nix/2.1.2";
      inputs.nixpkgs.follows = "nixpkgs";
    };
  };

  outputs =
    {
      self,
      nixpkgs,
      bun2nix,
    }:
    {
      packages = nixpkgs.lib.genAttrs [ "x86_64-linux" "aarch64-linux" ] (
        system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          inherit (pkgs) lib;
          # bun.lock is lockfileVersion 2, which needs Bun 1.4; nixpkgs has 1.3.
          bun = pkgs.bun.overrideAttrs rec {
            version = "1.4.5";
            src =
              {
                x86_64-linux = pkgs.fetchurl {
                  url = "https://github.com/oven-sh/bun/releases/download/bun-v${version}/bun-linux-x64.zip";
                  hash = "sha256-lFWbO1KJlaSUUvnyQEzsdPLv19BuCgAKjNIUsCw2Zus=";
                };
                aarch64-linux = pkgs.fetchurl {
                  url = "https://github.com/oven-sh/bun/releases/download/bun-v${version}/bun-linux-aarch64.zip";
                  hash = "sha256-GGVqO/DqVkH1eWrkITt1JVV5pwoP3tLzN5M3hVaM34Q=";
                };
              }
              .${system};
          };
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
                ./src/lib/sdk/generated/wasm-bindgen
              ];
            };
            nativeBuildInputs = [
              bun
              bun2nix.packages.${system}.default.hook
            ];
            inherit bunDeps;
            buildPhase = ''
              runHook preBuild
              bun scripts/precompress.mjs --seed $out src/lib/sdk/generated/wasm-bindgen node_modules/@element-hq/element-call-embedded/dist
              runHook postBuild
            '';
            dontInstall = true;
          };
          site =
            { homeserver ? "matrix.org" }:
            pkgs.stdenv.mkDerivation {
              pname = "chat";
              version = self.shortRev or self.dirtyShortRev or "dev";
              # The SDK's wasm and bindings are committed (src/lib/sdk/generated): building them
              # takes a Rust toolchain and ~25 minutes (sdk/build.sh), so it isn't done here.
              src = lib.fileset.toSource {
                root = ./.;
                fileset = lib.fileset.difference ./. (
                  lib.fileset.unions [
                    (lib.fileset.maybeMissing ./node_modules)
                    (lib.fileset.maybeMissing ./build)
                    (lib.fileset.maybeMissing ./.svelte-kit)
                    (lib.fileset.maybeMissing ./sdk/.build)
                    (lib.fileset.maybeMissing ./static/element-call)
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
              # Vite's bundler (rolldown) and Tailwind are prebuilt native modules that need
              # libstdc++ and libgcc_s.
              LD_LIBRARY_PATH = lib.makeLibraryPath [ pkgs.stdenv.cc.cc.lib ];
              # The server the sign-in screen suggests.
              VITE_HOMESERVER = homeserver;
              buildPhase = ''
                runHook preBuild
                bun run build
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
        }
      );
    };
}
