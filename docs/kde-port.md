# 把 LinuxHub 的桌面从 GNOME 换成 KDE：KWin + HuskWD 后端方案

> 状态：**设计 + 代码骨架，未编译、未在真机验证**。本文记录的每一条结论都来自对本仓库代码的阅读，标注了出处；凡是推断的地方统一写成「待验证」。

## 1. 为什么不能「换个包」就算换成 KDE

LinuxHub 的桌面不是普通意义上的「装个桌面环境」，桌面进程本身就是**显示链路的第一环**：

```
guest: mutter --wd ──(unix socket)──► libdisplay_daemon（App 进程内，broker）
                                            │ SCM_RIGHTS 传 dma-buf fd
app:   libdisplay_consumer ◄────────────────┘
            │ dequeueBuffer / queueBuffer
            ▼
       SurfaceView 的 BufferQueue ──► SurfaceFlinger
```

出处：`app/src/main/cpp/wd/wd_bridge.c` 文件头注释（协议层为 Anland，GPL-3.0，见 `app/src/main/cpp/wdproto/`）。

关键事实：

1. `gnome-shell` 是**以 Wayland 合成器身份**启动的，通过环境变量 `HUSK_WD_SOCKET` 连到 App 进程内的 WD 服务，见 `app/src/main/java/com/doro/terminal/shell/linux/GnomeDesktopCompatibility.kt:123,168`。
2. 仓库里放了一份**打过补丁的** `libmutter-14.so.0.0.0`（`app/src/main/assets/husk/mutter-wd/`），HuskWD（`--wd`）后端是编进这个库里的。也就是说：**「桌面」= 合成器 + 后端**，二者是同一个二进制。
3. `startplasma` 只负责起 Plasma 的 shell 进程；真正把画面送到 Android 的是 KWin。KWin 没有、也无法通过配置获得 HuskWD 后端。

结论：要让 KDE 成为这个项目的桌面，必须给 **KWin 写一个等价的平台后端（platform plugin）**，把 Anland 显示协议和输入通道接进去。这就是本目录要做的事。

## 2. 现状与目标

| 层面 | 现在的 GNOME 实现 | KDE 侧必须提供的东西 |
|---|---|---|
| 合成器/显示服务 | Mutter 46（打补丁，`--wd` 后端） | KWin（Plasma 6）平台插件 `kwin_huskwd` |
| 输出（显示器） | Mutter 的 MetaOutput，尺寸来自 `CTRL_MSG_SCREEN_INFO` | `KWin::Output` 子类，尺寸/刷新率同样来自 screen_info |
| 渲染后端 | Clutter/EGL，渲染到 dma-buf | KWin 的 EglBackend/Scene，渲染到同一批 dma-buf |
| 缓冲分配 | gbm（`wd/gbm_alloc.c`） | 同样走 gbm，或复用主机侧已 deposit 的 fd 环 |
| 输入 | Anland 协议 `INPUT_TYPE_*`（`wdproto/common/protocol.h`） | 转成 KWin 的 input 事件（Pointer/Touch/Keyboard） |
| 剪贴板 | `INPUT_TYPE_CLIPBOARD` / `OUTPUT_TYPE_CLIPBOARD` | KWin 的 Clipboard 与 DataSource 桥接 |
| 刷新率 | `INPUT_TYPE_DISPLAY_REFRESH` | 驱动 `Output::setRefreshRate` |
| 会话层 | `GnomeDesktopCompatibility.kt`（启动/重启/停止/自检） | 等价的一份 KDE 会话控制器 |

## 3. 代码骨架说明（`patches/kwin-huskwd/`）

| 文件 | 作用 | 完成度 |
|---|---|---|
| `huskwd_producer.h/.cpp` | Anland **producer 侧**客户端：连 broker、`PRODUCER_HELLO` 握手、收 `SCREEN_INFO`、`PICKUP_FDS` 取回 dma-buf 环、读数据通道里的输入事件 | 握手与事件解析按 `wdproto/common/protocol.h`、`wdproto/libdisplay_daemon/display_daemon.c` 逐条对齐，逻辑完整；缓冲轮转/渲染同步留 TODO |
| `huskwd_backend.h/.cpp` | `KWin::Platform` 子类：创建 Output、把 producer 拉起来、生命周期 | 骨架，KWin 私有头 API 以 6.x 为准，函数体多为 TODO |
| `CMakeLists.txt` | 以 KWin 私有头做 out-of-tree 平台插件 | 未验证 |
| `metadata.json` | KPlugin 元数据（插件类型 platform） | 未验证，需对照目标 KWin 版本调整键名 |

**为什么 producer 侧要重写一遍**：`mutter --wd` 的 producer 代码在打完补丁的 Mutter 里，本仓库只有编好的 `.so`，没有源码。这既是这次移植最大的成本，也是最重要的结构性建议：**应当先在 Mutter 补丁里把 producer 抽成独立静态库（`libhuskwd_producer`），Mutter 和 KWin 共用**，而不是各写一份。`huskwd_producer.cpp` 就是按这个目标写的（零 KWin 依赖，只依赖 `wdproto/common/`）。

## 4. 分阶段计划与验收标准

**阶段 0（已完成）**
- fork 仓库、写设计文档、落 producer/backend 骨架、KDE 运行时的包清单。
- 验收：文件结构清晰、协议常量与上游逐字一致。

**阶段 0.5（已完成，协议层验证）**
- `huskwd_producer` + `huskwd_framesink` 在 x86_64 Linux 上编译通过（`-Wall -Wextra` 零告警），
  并用 `huskwd_mocktest` 端到端跑通：握手 → 5 个 fd 槽位 → `BUFS_READY` 的 SCM_RIGHTS dma-buf →
  mmap → 宿主 select（shm 索引 + eventfd）→ 画彩条 → 回 frame-done（1 字节槽位号）→ 宿主校验像素。
- 结果：PASS，10 帧。这一步把「协议理解是否正确」从推断变成了实测。

**阶段 0.6（已完成，接线方式被纠正）**
- 发现上一版假设错了：KWin 6 的输出后端**不是可加载插件**。`src/main_wayland.cpp` 里后端是枚举
  （`Kms/X11/Wayland/Virtual`），`KWin::Plugin` 只服务于 effects 一类扩展。LinuxHub 对 Mutter 的做法就是
  改源码重编（`libmutter-14.so.0.0.0`），KWin 只能照抄。
- 因此产出物改为 **KWin 源码补丁** `kwin-patch/0001-huskwd-backend.patch`：新增 `src/backends/huskwd/`
  （`OutputBackend` / `Output` / `AbstractEglBackend` / `OutputLayer` 四个子类 + 已验证的协议层），
  并在 `main_wayland.cpp` 里按 `$HUSK_WD_SOCKET` 选择该后端。
- 已验证：补丁对上游 `v6.1.5` `git apply --check` 干净通过；协议层在补丁树内 `-Wall -Wextra` 编译通过。
- 未验证：KWin 侧 5 个文件没有真正编译（本机无 Qt 6.6/KF6），上屏未验证。

**阶段 1：点亮静态画面**
- 在 Ubuntu 24.04 arm64 上装 Plasma 6（`runtime/kde-6/` 的包集），把 producer 编成 `libhuskwd_producer.a`。
- KWin 平台插件先只做一件事：`SCREEN_INFO` → 建 Output，创建交换链，每帧把纯色/测试图写进 dma-buf。
- 验收：Android 侧看到 KWin 输出的纯色画面并随旋转/尺寸变化更新，无斜条纹（斜条纹 = stride 用错，参考 `display_daemon.c` 里关于旧尺寸导致变形的注释）。

**阶段 2：KWin 正常渲染**
- 接 EGL/dma-buf 导入（`EGL_EXT_image_dma_buf_import` / `EGL_ANDROID_image_native_buffer`），把 KWin 的场景渲染目标换成 producer 的缓冲。
- 验收：Plasma 桌面、任务栏、窗口正常显示，动画不撕裂。

**阶段 3：输入**
- 把 `INPUT_TYPE_TOUCH/KEY/POINTER_*` 转成 KWin 输入事件；触摸到指针的映射、长按右键、双指滚动。
- 验收：能点开始菜单、拖窗口、输入法出字。

**阶段 4：会话与系统集成**
- 仿 `GnomeDesktopCompatibility.kt` 写 `KdeDesktopCompatibility.kt`：启动 `startplasma-wayland`（在 kwin_huskwd 之上）、崩溃重启、`pgrep` 自检、日志落 `/tmp/doro-kwin.log`。
- `ContainerModels.kt` 的 `InstallComponent` 增加 KDE flavor（包见 `runtime/kde-6/sources.lock.json`）。
- 验收：`EnvironmentSelfCheck` 能报「kwin 在跑」，切换桌面不用重装 rootfs。

**阶段 5：打磨**
- 剪贴板双向、文件拖拽、刷新率自适应（`INPUT_TYPE_DISPLAY_REFRESH`）、多显示器（当前协议单屏）。

## 5. 已知风险

1. **KWin 平台插件 API 不稳定**：KWin 的 platform plugin 属于私有接口，6.x 各小版本间会变；必须锁死版本（`sources.lock.json` 里锁了 plasma 版本），每次升级重编。
2. **输入注入路径**：Mutter 用的是 Clutter 的输入栈，KWin 是 InputRedirection/InputBackend，两套模型不同；触摸→指针的语义要重新定。
3. **性能**：KWin 的合成开销高于 Mutter（尤其 OpenGL 场景），在 Husk（无 root、共享 Android 内核）下帧率可能不达 60。
4. **无法在此环境验证**：本机没有 Android SDK/NDK、没有 arm64 设备，所有 C++ 只做了协议层的静态对齐。
