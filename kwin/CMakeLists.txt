# SPDX-License-Identifier: CC0-1.0

cmake_minimum_required(VERSION 3.20)
project(liquidglass-kwin VERSION 1.0.0)

find_package(ECM 6.0.0 REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)

find_package(Qt6 CONFIG REQUIRED COMPONENTS Core Gui Widgets)
find_package(KF6 REQUIRED COMPONENTS Config CoreAddons)
find_package(KDecoration3 REQUIRED)
find_package(XCB REQUIRED COMPONENTS XCB)
# Effects use KWin's internal API, which changes between minor versions.
find_package(KWin 6.8 REQUIRED COMPONENTS kwin)

kcoreaddons_add_plugin(liquidglass INSTALL_NAMESPACE "kwin/effects/plugins")
target_sources(liquidglass PRIVATE liquidglass.cpp main.cpp liquidglass.qrc)
kconfig_add_kcfg_files(liquidglass liquidglassconfig.kcfgc)
target_link_libraries(liquidglass PRIVATE
    KWin::kwin
    KF6::ConfigGui
    KDecoration3::KDecoration
    XCB::XCB
)
