# The KWin effect. It has to be built against the KWin that runs it, so take kdePackages from the
# same nixpkgs as the desktop.
{
  lib,
  stdenv,
  cmake,
  kdePackages,
  libepoxy,
  libdrm,
  libxcb,
  vulkan-headers,
  vulkan-loader,
  wayland,
}:
stdenv.mkDerivation {
  pname = "liquid-glass-kwin";
  version = "1.0.0";
  src = lib.cleanSource ../kwin;

  nativeBuildInputs = [
    cmake
    kdePackages.extra-cmake-modules
  ];
  buildInputs = [
    kdePackages.kwin
    kdePackages.kdecoration
    kdePackages.kconfig
    kdePackages.kcoreaddons
    kdePackages.kwindowsystem
    kdePackages.qtbase
    kdePackages.qtdeclarative
    libepoxy
    libdrm
    libxcb
    vulkan-headers
    vulkan-loader
    wayland
  ];
  dontWrapQtApps = true; # a plug-in only

  meta = {
    description = "Liquid Glass for KDE Plasma: refraction, blur and rim light behind translucent windows";
    homepage = "https://github.com/SannyGrooves/liquid-glass";
    license = [
      lib.licenses.gpl2Plus
      lib.licenses.mit
    ];
    platforms = lib.platforms.linux;
  };
}
