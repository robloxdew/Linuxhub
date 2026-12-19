# KWin 6.1.5 + HuskWD 后端（补丁）

## 为什么是补丁，不是插件

上一版把后端写成了“平台插件”（`metadata.json` + 装到 `kwin/plugins/platforms/`）。**这条路在 KWin 6 上不成立**：
`src/main_wayland.cpp` 里后端是硬编码的枚举（`Kms / X11 / Wayland / Virtual`），
`KWin::Plugin` / `PluginFactory` 只用于 effects 之类的二进制扩展，输出后端是编进 `kwin` 可执行文件里的。

所以 LinuxHub 走 Mutter 的同一种做法：**改源码 + 重编**（他们那份 `libmutter-14.so.0.0.0` 就是这么来的）。

## 这个补丁做了什么

```
src/backends/huskwd/CMakeLists.txt       把源文件挂到 kwin 目标上
src/backends/huskwd/huskwd_producer.*    Anland producer 客户端（握手 / 5 个 fd 槽位 / 输入事件）
src/backends/huskwd/huskwd_framesink.*   帧接收端（dma-buf 环 / eventfd 节拍 / 回 frame-done）
src/backends/huskwd/huskwd_backend.*     OutputBackend 子类，data 通道挂 QSocketNotifier
src/backends/huskwd/huskwd_output.*      Output 子类（SCREEN_INFO → 模式集 / 刷新率）
src/backends/huskwd/huskwd_egl_backend.* AbstractEglBackend，用 EGL_PLATFORM_DEVICE 而不是 GBM
src/backends/huskwd/huskwd_layer.*       OutputLayer：把宿主给的 dma-buf 导入成 FBO 直接渲染
src/backends/huskwd/wdproto/common/*     直接 vendor 上游 Anland 的协议头与 socket 工具
src/backends/CMakeLists.txt              + add_subdirectory(huskwd)
src/main_wayland.cpp                     有 $HUSK_WD_SOCKET 时选 Huskwd 后端
```

启动方式：guest 里 `kwin_wayland` 直接起来就行——环境变量 `HUSK_WD_SOCKET` 已经由 App 注入
（`GnomeDesktopCompatibility.kt` 里那句 `export HUSK_WD_SOCKET=...` 换成 plasma 的启动脚本即可）。

## 状态（别当成能跑的成品）

| 部分 | 状态 |
|---|---|
| 协议层（producer + framesink） | **已实测通过**：`huskwd_mocktest` 端到端 10 帧像素校验 PASS（见 `../patches/kwin-huskwd/README.md`）|
| 补丁能否应用 | **已验证**：对上游 tag `v6.1.5` `git apply --check` 干净通过 |
| KWin 侧 5 个文件 | 按 6.1.5 真实头文件（`outputbackend.h` / `output.h` / `abstract_egl_backend.h` / `opengl/gltexture.h`）写的，**未编译过**——本机没有 Qt 6.6+ / KF6 |
| 上屏效果 | 未验证 |

## 编译

需要 Qt 6.6+、KF6 6.x、epoxy、libdrm、gbm、wayland；Ubuntu 24.04 的包足够：

```bash
sudo apt build-dep kwin-wayland        # 或按 KDE 文档装 kf6/qt6 dev 包
git clone --depth 1 -b v6.1.5 https://invent.kde.org/plasma/kwin.git
cd kwin && git apply /path/to/0001-huskwd-backend.patch
cmake -B build -DCMAKE_BUILD_TYPE=Release -DKWIN_BUILD_X11=OFF
cmake --build build -j$(nproc)
```

第一次编译最可能报错的地方，按概率排序：

1. `importDmaBufAsTexture()` 的 `DmaBufAttributes` 字段名（`pitch` vs `stride`，6.1.5 是 `pitch`）
2. `OutputLayerBeginFrameInfo` 的字段（6.1.5 是 `renderTarget` / `repaint`）
3. `SoftwareVsyncMonitor::setRefreshRate` 的参数类型（`uint32_t` mHz）
4. `Session::create(Session::Type::Noop)` 的枚举名

这几处都是“照着 6.1.5 源码抄的”，如果目标版本不是 6.1.5，按报错对齐即可。
