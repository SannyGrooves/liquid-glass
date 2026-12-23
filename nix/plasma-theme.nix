# Plasma's own theme with clearer panels and popups. Breeze covers 85% of what is behind them, and
# glass does not show through that. Everything else still comes from Breeze and the colour scheme.
# Plasma takes these pictures only while something blurs the background, so a computer that cannot
# do that keeps panels that are easy to read.
{
  lib,
  runCommandLocal,
  writeText,
  kdePackages,
  opacity ? 50, # percent
}:
let
  metadata = writeText "metadata.json" (
    builtins.toJSON {
      KPlugin = {
        Id = "liquid-glass";
        Name = "Liquid Glass";
        Description = "Breeze with clear panels and popups";
        Version = "1.0";
        License = "LGPL-2.1-or-later"; # Breeze's
      };
      X-Plasma-API = "5.0";
    }
  );
  part = "0." + lib.fixedWidthNumber 2 opacity;
in
assert lib.assertMsg (opacity >= 20 && opacity <= 85) "liquid-glass: opacity must be from 20 to 85";
runCommandLocal "liquid-glass-plasma-theme" { } ''
  from=${lib.getLib kdePackages.libplasma}/share/plasma/desktoptheme/default
  to=$out/share/plasma/desktoptheme/liquid-glass
  mkdir -p $to
  cp ${metadata} $to/metadata.json
  cp $from/plasmarc $to/
  for picture in $(cd $from && find translucent -name '*.svgz'); do
    mkdir -p $to/$(dirname $picture)
    zcat $from/$picture > picture.svg
    if [ $picture != translucent/widgets/background.svgz ]; then
      grep -q 'opacity:0\.85\b' picture.svg || { echo "Breeze changed: $picture has no part of 85%"; exit 1; }
    fi
    sed -E 's/\bopacity:0\.85\b/opacity:${part}/g; s/\bopacity:0\.875\b/opacity:${part}/g' picture.svg | gzip -n > $to/$picture
  done
''
