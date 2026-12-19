# KWin 平台插件：HuskWD 后端
#
# 三个构建目标：
#   huskwd_core        不依赖 KWin 的协议层（producer + 帧接收），Mutter 也能复用
#   kwin_huskwd        KWin 平台插件（依赖 KWin 私有头，见 README 的版本锁）
#   huskwd_mocktest    端到端自测：进程内假扮 daemon+consumer，验证帧链路
#   huskwd_smoketest   真机冒烟：连真实 HUSK_WD_SOCKET，画彩条上屏
cmake_minimum_required(VERSION 3.22)
project(kwin_huskwd LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT LINUXHUB_WDPROTO)
    message(FATAL_ERROR "需要 -DLINUXHUB_WDPROTO=<Linuxhub>/app/src/main/cpp/wdproto")
endif()

# wdproto 只有 common/ 两个文件（协议头 + socket 工具），直接编进目标即可
set(WDPROTO_COMMON ${LINUXHUB_WDPROTO}/common/socket_utils.c)

add_library(huskwd_core STATIC
    huskwd_producer.cpp
    huskwd_framesink.cpp
    ${WDPROTO_COMMON}
)
target_include_directories(huskwd_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${LINUXHUB_WDPROTO}
)
target_compile_options(huskwd_core PRIVATE -Wall -Wextra)

# ---- 自测与冒烟工具（不依赖 KWin，可在任意 Linux 上编）----
add_executable(huskwd_mocktest tools/huskwd_mocktest.cpp)
target_link_libraries(huskwd_mocktest PRIVATE huskwd_core)

add_executable(huskwd_smoketest tools/huskwd_smoketest.cpp)
target_link_libraries(huskwd_smoketest PRIVATE huskwd_core)

# ---- KWin 平台插件（可选：找不到 KWin 私有头时跳过）----
option(BUILD_KWIN_PLUGIN "构建 KWin 平台插件" ON)
if(BUILD_KWIN_PLUGIN)
    find_package(Qt6 REQUIRED COMPONENTS Core Gui)
    find_package(KF6 REQUIRED COMPONENTS CoreAddons Config)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(KWIN IMPORTED_TARGET kwin)

    if(KWIN_FOUND)
        add_library(kwin_huskwd MODULE
            huskwd_backend.cpp
            huskwd_output.cpp
        )
        target_include_directories(kwin_huskwd PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(kwin_huskwd PRIVATE
            huskwd_core
            Qt6::Core Qt6::Gui
            KF6::CoreAddons KF6::Config
            PkgConfig::KWIN
            EGL GLESv2
        )
        install(TARGETS kwin_huskwd
            LIBRARY DESTINATION ${QT6_INSTALL_PLUGINS}/kwin/plugins/platforms/huskwd)
        install(FILES metadata.json
            DESTINATION ${QT6_INSTALL_PLUGINS}/kwin/plugins/platforms/huskwd)
    else()
        message(WARNING "找不到 kwin 私有头（kwin-dev / plasma-workspace-dev），跳过插件目标")
    endif()
endif()
