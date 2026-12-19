# Bun 1.5.0 from its release, the version package.json names; nixpkgs has 1.4.5.
{
  bun,
  fetchurl,
  stdenv,
}:
bun.overrideAttrs rec {
  version = "1.5.0";
  src =
    {
      x86_64-linux = fetchurl {
        url = "https://github.com/oven-sh/bun/releases/download/bun-v${version}/bun-linux-x64.zip";
        hash = "sha256-qIJw1DASw90L9B8Zd691OFHDg7F5yImuHbqCLENTO44=";
      };
      aarch64-linux = fetchurl {
        url = "https://github.com/oven-sh/bun/releases/download/bun-v${version}/bun-linux-aarch64.zip";
        hash = "sha256-JPAjC8twdHz0iSAZeiK6TgV9Z2NjgaOnZLanf3Bi8Vk=";
      };
      aarch64-darwin = fetchurl {
        url = "https://github.com/oven-sh/bun/releases/download/bun-v${version}/bun-darwin-aarch64.zip";
        hash = "sha256-8ZTCyXwYzzseVbW+hrzG8x2PthThltomaYbfRAJ+bmc=";
      };
    }
    .${stdenv.hostPlatform.system};
}
