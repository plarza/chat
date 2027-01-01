{
  description = "Chat: a Matrix client for the web, built to static files, and what its server runs";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.11";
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
          # What makes WebAssembly: that is the same whichever machine did, so it is this one's own where that is known (`--impure`), and else that of the
          # one that builds for our hosts (homelab's mac/release), whose Intel is an imitation that FTLC doesn't run on.
          here = nixpkgs.legacyPackages.${builtins.currentSystem or "aarch64-linux"};
          bun = pkgs.callPackage ./nix/bun.nix { };
          bunDeps = bun2nix.packages.${system}.default.fetchBunDeps { bunNix = ./bun.nix; };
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
          deps = pkgs.runCommand "chat-deps" { } (
            lib.concatMapStrings (
              o: "mkdir -p $out/${o.name}; cp -r --no-preserve=mode ${o.from}/. $out/${o.name}/\n"
            ) ours
          );
          # Only the C of them, by what is in it: another shader or script of theirs compiles nothing anew.
          depsC = on: on.runCommand "chat-deps-c" { } (
            lib.concatMapStrings (
              o:
              "mkdir -p $out/${o.name}; "
              + lib.concatMapStrings (
                at:
                "ln -s ${
                  builtins.path {
                    name = "${o.name}-${at}";
                    path = "${o.from}/${at}";
                    filter =
                      path: type:
                      type == "directory" || lib.any (e: lib.hasSuffix e path) [ ".c" ".h" ".inc" ] || lib.hasInfix "/ftlc/" path;
                  }
                } $out/${o.name}/${at}\n"
              ) [ "engine" "c" ]
            ) ours
          );
          # The compiler of the app and its engine, as std's engine/ftlc/get.sh has it: its version and sums are read from there.
          ftlc =
            let
              at = builtins.path {
                name = "ftlc-ours";
                path = "${(lib.findFirst (o: o.name == "std") null ours).from}/engine/ftlc";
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
            postPatch = "ln -s ${depsC here} .deps";
            buildPhase = ''
              patchShebangs web deps.sh
              mkdir -p web/build
              ONLY_C=1 web/make.sh
            '';
            installPhase = "mkdir $out && cp web/build/page.wasm web/build/core.wasm web/build/film.wasm $out/";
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
                    # What the server runs is packaged by itself, below.
                    ./push
                    ./relay
                  ]
                );
              };
              nativeBuildInputs = [
                bun
                bun2nix.packages.${system}.default.hook
              ];
              inherit bunDeps;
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
              # Static files: nothing to patch or strip.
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
          push = pkgs.stdenv.mkDerivation {
            pname = "chat-push";
            version = "4";
            src = lib.fileset.toSource {
              root = ./.;
              fileset = lib.fileset.unions [
                ./push/gateway.c
                ./push/make.sh
              ];
            };
            postPatch = "ln -s ${depsC pkgs} .deps; patchShebangs push";
            buildPhase = "mkdir -p $out/bin; push/make.sh $out/bin/chat-push";
            dontInstall = true;
            meta.mainProgram = "chat-push";
          };
          # Carries a call between two who can't reach each other (relay/).
          relay = pkgs.stdenv.mkDerivation {
            pname = "chat-relay";
            version = "1";
            src = ./relay;
            buildPhase = "mkdir -p $out/bin; $CC -std=gnu23 -O3 -Wall -Wextra relay.c -o $out/bin/chat-relay";
            dontInstall = true;
            meta.mainProgram = "chat-relay";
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
      # What nixbot builds on every push (ci.aza.network): the site, the push gateway and the
      # relay as production runs them, and the type check.
      checks.x86_64-linux =
        let
          built = self.packages.x86_64-linux;
        in
        {
          inherit (built) default push relay;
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
