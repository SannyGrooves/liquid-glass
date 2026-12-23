# Liquid Glass on KDE Plasma 6, for the whole system. A user's own settings still win.
{ config, lib, pkgs, ... }:
let
  cfg = config.programs.liquid-glass;
  strengths = {
    subtle = { refraction = 100; rimLight = 100; blur = 4; opacity = 65; };
    standard = { refraction = 160; rimLight = 200; blur = 3; opacity = 50; };
    strong = { refraction = 240; rimLight = 260; blur = 2; opacity = 40; };
  };
  percent = lib.types.ints.between 0;
in
{
  options.programs.liquid-glass = {
    enable = lib.mkEnableOption "the Liquid Glass effect for KDE Plasma, in place of KWin's blur";
    strength = lib.mkOption {
      type = lib.types.enum (lib.attrNames strengths);
      default = "standard";
      description = "Sets the four numbers below together.";
    };
    refraction = lib.mkOption {
      type = percent 300;
      default = strengths.${cfg.strength}.refraction;
      defaultText = "from strength";
      description = "How far the edge bends what is behind it, in percent of the GNOME version.";
    };
    rimLight = lib.mkOption {
      type = percent 300;
      default = strengths.${cfg.strength}.rimLight;
      defaultText = "from strength";
      description = "Light along the edge, in percent of the GNOME version, which draws it over the panel and not under it.";
    };
    blur = lib.mkOption {
      type = lib.types.ints.between 1 15;
      default = strengths.${cfg.strength}.blur;
      defaultText = "from strength";
      description = "Blur strength, on the scale of KWin's own blur effect.";
    };
    opacity = lib.mkOption {
      type = lib.types.ints.between 20 85;
      default = strengths.${cfg.strength}.opacity;
      defaultText = "from strength";
      description = "How much panels, popups and menus cover, in percent.";
    };
  };

  config = lib.mkIf cfg.enable {
    environment.systemPackages = [
      (pkgs.callPackage ./kwin-effect.nix { })
      (pkgs.callPackage ./plasma-theme.nix { inherit (cfg) opacity; })
    ];

    environment.etc = {
      "xdg/kwinrc".text = ''
        [Plugins]
        blurEnabled=false
        liquidglassEnabled=true

        [Effect-liquidglass]
        BlurStrength=${toString cfg.blur}
        Refraction=${toString cfg.refraction}
        RimLight=${toString cfg.rimLight}
      '';
      "xdg/plasmarc".text = ''
        [Theme]
        name=liquid-glass
      '';
      # Menus of programs. They stay clear on a computer that cannot blur, so they cover more.
      "xdg/breezerc".text = ''
        [Style]
        MenuOpacity=${toString (lib.min 90 (cfg.opacity + 20))}
      '';
    };
  };
}
