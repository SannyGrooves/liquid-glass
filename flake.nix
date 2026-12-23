{
  description = "Liquid Glass for NixOS: a KWin effect and Plasma style for KDE Plasma 6, and the GNOME Shell extension";

  inputs.nixpkgs.url = "https://channels.nixos.org/nixos-26.11/nixexprs.tar.xz";

  outputs =
    { self, nixpkgs }:
    let
      systems = [
        "x86_64-linux"
        "aarch64-linux"
      ];
      each = make: nixpkgs.lib.genAttrs systems (system: make nixpkgs.legacyPackages.${system});
    in
    {
      # Compiles the effect with the packages of the system that uses it, so it always fits its KWin.
      nixosModules.default = ./nix/module.nix;

      packages = each (pkgs: rec {
        default = kwin-effect;
        kwin-effect = pkgs.callPackage ./nix/kwin-effect.nix { };
        plasma-theme = pkgs.callPackage ./nix/plasma-theme.nix { };
        gnome-extension = pkgs.callPackage ./nix/gnome-extension.nix { };
      });
    };
}
