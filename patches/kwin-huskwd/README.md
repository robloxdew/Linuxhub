# kwin-huskwd —— 给 KWin 写一个 HuskWD 平台后端

把 LinuxHub 的桌面从 GNOME（Mutter 46 + `--wd`）换成 KDE（KWin + 同一套 Anland 显示协议）的必要组件。

> **状态：协议层已在 x86_64 Linux 上端到端跑通（`huskwd_mocktest` → PASS，10 帧像素校验通过）；KWin 侧（`huskwd_backend.*` / `huskwd_output.*`）仍是按 Plasma 6 私有 API 写的壳，未编译。**

## 为什么需要这个

LinuxHub 的桌面进程**就是**显示链路的生产者：`gnome-shell` 以 Wayland 合成器身份通过 `HUSK_WD_SOCKET` 连到 App 进程内的 WD 服务（`GnomeDesktopCompatibility.kt:123,168`），HuskWD 后端被编进了仓库里那份打过补丁的 `libmutter-14.so.0.0.0`。KWin 没有这个后端，所以 `startplasma` 直接起是黑屏。完整分析见 `docs/kde-port.md`。

## 目录

```
huskwd_producer.h/.cpp    Anland producer 客户端（握手、5 个 fd 槽位、输入事件解析）—— 不依赖 KWin
huskwd_framesink.h/.cpp   帧接收端：BUFS_READY 的 dma-buf 环 → mmap → 画测试图 → 回 frame-done
huskwd_output.h/.cpp      KWin::Output 子类（SCREEN_INFO → 模式集/刷新率）—— 依赖 KWin 私有头
huskwd_backend.h/.cpp     KWin::Platform 子类骨架（egl backend / input backend 待填）
tools/huskwd_mocktest.cpp 端到端自测：进程内假扮 daemon+consumer，无需 Android
tools/huskwd_smoketest.cpp 真机冒烟：连真实 socket 画彩条
metadata.json / CMakeLists.txt
```

## 已验证的部分（阶段 1 的协议链路）

`huskwd_mocktest` 在同一个进程里起两半：一边假扮 broker+consumer（accept、发 SCREEN_INFO、回
5 个 fd、推 BUFS_READY、写 shm 索引 + eventfd、收 frame-done），另一边跑真实的
`Producer` + `FrameSink`。断言：握手顺序、fd 槽位、BUFS_READY 的 SCM_RIGHTS 解析、mmap、
按槽位号回帧、像素真的被写入。

```
$ ./huskwd_mocktest
mock: 10 帧全部校验通过
结果: PASS（host=0, frames=10）
```

> 踩坑记录：`FrameSink::reset()` 最初连通道一起清（munmap shm），而 `attachBuffers()`
> 内部会调 `reset()`，于是挂上缓冲的瞬间 shm 映射就没了，`waitForSlot()` 永远返回 -1。
> 现在通道生命周期归 `Producer`，`reset()` 只清缓冲槽位。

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
