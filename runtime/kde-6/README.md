# KDE Plasma 6 运行时（HuskWD 后端）

GNOME 版 LinuxHub 的桌面来自 `runtime/gnome-46/` 与 `assets/husk/mutter-wd/` 里那份打过补丁的
Mutter。KDE 版需要的是 **Plasma 6 + 带 HuskWD 后端的 KWin**，两者缺一不可：

| 组件 | 来源 | 说明 |
|---|---|---|
| plasma-desktop / plasma-workspace | Ubuntu 24.04 universe（KDE 6.1） | 桌面外壳、任务栏、设置 |
| kwin-wayland | 同上 | 合成器；**必须换成打过 huskwd 后端的版本** |
| kwin-huskwd | 本仓库 `patches/kwin-huskwd/` | 平台插件，见其 README |
| breeze / breeze-icon-theme | 同上 | 默认主题与图标 |

`gnome-shell` / `mutter` / `nautilus` 等 GNOME 组件不需要安装；`gnome-keyring` 若被其它应用依赖可保留。

> 状态：包清单（`sources.lock.json`）已按 Ubuntu 24.04 的 Plasma 6.1 整理，**尚未在设备上验证**。
> 真正能让桌面跑起来的是 KWin 的 HuskWD 后端，纯装 Plasma 包只会黑屏——原因见 `docs/kde-port.md`。
