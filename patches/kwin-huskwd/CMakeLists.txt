# KWin 平台插件：HuskWD 后端
# 目标：把 Anland 显示协议接进 KWin，让 Plasma 6 的桌面能上到 Android SurfaceFlinger。
cmake_minimum_required(VERSION 3.22)
project(kwin_huskwd LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# 本仓库的 wdproto（common/ + socket 工具），必须显式给出
if(NOT LINUXHUB_WDPROTO)
    message(FATAL_ERROR "需要 -DLINUXHUB_WDPROTO=<Linuxhub>/app/src/main/cpp/wdproto")
endif()
add_subdirectory(${LINUXHUB_WDPROTO} ${CMAKE_BINARY_DIR}/wdproto)

find_package(Qt6 REQUIRED COMPONENTS Core Gui)
find_package(KF6 REQUIRED COMPONENTS CoreAddons Config)
# KWin 私有头：由 kwin-dev / plasma-workspace-dev 提供，路径随发行版不同
find_package(PkgConfig REQUIRED)
pkg_check_modules(KWIN REQUIRED IMPORTED_TARGET kwin)

add_library(kwin_huskwd MODULE
    huskwd_backend.cpp
    huskwd_producer.cpp
)

target_include_directories(kwin_huskwd PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${LINUXHUB_WDPROTO}
    ${KWIN_INCLUDE_DIRS}
)

target_link_libraries(kwin_huskwd PRIVATE
    Qt6::Core Qt6::Gui
    KF6::CoreAddons KF6::Config
    PkgConfig::KWIN
    wdproto_common
    EGL GLESv2 gbm drm
)

install(TARGETS kwin_huskwd
    LIBRARY DESTINATION ${QT6_INSTALL_PLUGINS}/kwin/plugins/platforms/huskwd)
install(FILES metadata.json
    DESTINATION ${QT6_INSTALL_PLUGINS}/kwin/plugins/platforms/huskwd)
