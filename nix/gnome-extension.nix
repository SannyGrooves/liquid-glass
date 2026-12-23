# The GNOME Shell extension, unchanged. Its compiled scripts are in the repository; only the
# settings schema still has to be compiled.
{
  lib,
  stdenvNoCC,
  glib,
}:
let
  uuid = "liquid-glass@thinkingcoding1231.gmail.com";
  parts = [
    "metadata.json"
    "extension.js"
    "prefs.js"
    "stylesheet.css"
    "resources.gresource"
    "dist"
    "preferences"
    "shaders"
    "fonts"
    "icons"
    "media"
    "schemas"
  ];
in
stdenvNoCC.mkDerivation {
  pname = "gnome-shell-extension-liquid-glass";
  version = "0-unstable-2026-12";
  src = lib.cleanSource (../. + "/${uuid}");

  nativeBuildInputs = [ glib ];
  buildPhase = "glib-compile-schemas --strict schemas";
  installPhase = ''
    to=$out/share/gnome-shell/extensions/${uuid}
    mkdir -p $to
    for part in ${toString parts}; do cp -r $part $to/; done
  '';

  passthru.extensionUuid = uuid;
  meta = {
    description = "Liquid Glass for GNOME Shell 46 to 51";
    homepage = "https://github.com/ryohsuke1231/liquid-glass";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
  };
}
