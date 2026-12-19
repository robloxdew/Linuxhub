# kwin-huskwd —— 给 KWin 写一个 HuskWD 平台后端

把 LinuxHub 的桌面从 GNOME（Mutter 46 + `--wd`）换成 KDE（KWin + 同一套 Anland 显示协议）的必要组件。

> **状态：骨架，未编译、未在真机验证。** 协议部分（`huskwd_producer.*`）与上游 `wdproto/` 逐条对齐；KWin 侧（`huskwd_backend.*`）是按 Plasma 6 私有 API 的形状写的壳，编译前必须按目标版本校正。

## 为什么需要这个

LinuxHub 的桌面进程**就是**显示链路的生产者：`gnome-shell` 以 Wayland 合成器身份通过 `HUSK_WD_SOCKET` 连到 App 进程内的 WD 服务（`GnomeDesktopCompatibility.kt:123,168`），HuskWD 后端被编进了仓库里那份打过补丁的 `libmutter-14.so.0.0.0`。KWin 没有这个后端，所以 `startplasma` 直接起是黑屏。完整分析见 `docs/kde-port.md`。

## 目录

```
huskwd_producer.h/.cpp    Anland producer 客户端（握手、fd 环、输入事件解析）—— 不依赖 KWin
huskwd_backend.h/.cpp     KWin::Platform 子类骨架（output / egl backend / input backend）
metadata.json             KPlugin 元数据（平台插件）
CMakeLists.txt            out-of-tree 构建，链接 KWin 私有头
```

## 构建（在 aarch64 Ubuntu 24.04 上，Ubuntu 24.04 自带 Plasma 6.1）

```bash
sudo apt install -y \
  build-essential cmake ninja-build pkg-config \
  qt6-base-dev qt6-declarative-dev \
  libkf6coreaddons-dev libkf6config-dev libkf6windowsystem-dev \
  libegl-dev libgles-dev libdrm-dev libgbm-dev libinput-dev \
  libxkbcommon-dev plasma-workspace-dev   # 私有头随 kwin-dev / plasma-workspace-dev 提供

# 本仓库的 wdproto（协议与工具函数）需要在源码树里
cmake -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DLINUXHUB_WDPROTO=/path/to/Linuxhub/app/src/main/cpp/wdproto
cmake --build build
```

产物是 `kwin_huskwd.so` + `metadata.json`，装到 KWin 的插件目录：

```bash
sudo cmake --install build   # 目标：/usr/lib/aarch64-linux-gnu/qt6/plugins/kwin/plugins/platforms/huskwd/
```

启动：`KWIN_COMPOSE=O2ES kwin_wayland --platform huskwd`（具体选择后端的方式以目标版本为准）。

## 版本锁

KWin 平台插件用的是**私有 API**，跨小版本会变。本目录对应的形状来自 Plasma 6.2 的
`kwin/src/core/platform.h`。升级 Plasma 时必须：

1. 重新核对 `KWin::Platform` 的虚函数列表（我们实现了 `initialize / createOpenGLBackend /
   createInputBackend / createOutput / createScreens`）；
2. 重新核对 `metadata.json` 的必需键（部分版本要求 `org.kde.kwin.PluginType: platform`）；
3. 重新编 `.so` —— 不要跨版本复用二进制。

## 与 Mutter 方案的结构性建议

`mutter --wd` 的 producer 代码在打过补丁的 Mutter 里，本仓库只有编好的 `.so`，没有源码。
所以这次移植最大的一块成本是**重写 producer**。建议先在 Mutter 补丁里把 producer 抽成独立
静态库（`libhuskwd_producer`），让 Mutter 和 KWin 共用同一份实现——`huskwd_producer.cpp`
已经按「零 KWin 依赖、只依赖 wdproto/common/」的方式写好，可以直接迁移过去。

## 待办

- [ ] 阶段 1：Output + 纯色/测试图上屏（验收：Android 侧画面无斜条纹）
- [ ] 阶段 2：EGL dma-buf 导入 + KWin Scene 渲染（验收：Plasma 桌面、任务栏正常）
- [ ] 阶段 3：输入注入（验收：点开始菜单、拖窗口、输入法出字）
- [ ] 阶段 4：`KdeDesktopCompatibility.kt` 会话控制器 + `ContainerModels` 增加 KDE flavor
- [ ] 阶段 5：剪贴板双向、刷新率自适应、多显示器（协议当前单屏）
