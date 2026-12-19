/*
 * KWin 平台后端（HuskWD）实现骨架。
 * 注释里的 [TODO] 标出阶段 1~3 要补的部分，见 docs/kde-port.md 的分阶段计划。
 */
#include "huskwd_backend.h"

#include <QDebug>

#include <cstdlib>

namespace KWin
{

HuskWdPlatform::HuskWdPlatform()
    : m_socketPath(qEnvironmentVariable("HUSK_WD_SOCKET"))
{
    // 与 GnomeDesktopCompatibility.kt 一致：socket 由 App 进程内的 WdBridge 提供。
    // App 侧常量见 app/src/main/java/com/doro/terminal/shell/wd/WdBridge.kt（GUEST_SOCKET）。
}

HuskWdPlatform::~HuskWdPlatform() = default;

bool HuskWdPlatform::initialize()
{
    if (m_socketPath.isEmpty()) {
        qWarning() << "HuskWD: HUSK_WD_SOCKET 未设置，回退到无显示后端";
        return false;
    }

    m_producer = std::make_unique<HuskWD::Producer>();
    if (!m_producer->connectToDaemon(m_socketPath.toStdString())) {
        qWarning() << "HuskWD: 连不上 WD daemon" << m_socketPath;
        m_producer.reset();
        return false;
    }

    HuskWD::ScreenInfo info;
    if (!m_producer->waitForScreenInfo(&info)) {
        qWarning() << "HuskWD: 等不到 SCREEN_INFO";
        m_producer.reset();
        return false;
    }
    qInfo() << "HuskWD: screen" << info.width << "x" << info.height << "fmt" << info.format
            << "@" << info.refreshHz;

    // [TODO 阶段1] 保存 info，createOutput() 用它建 Output；方向变化时 broker 会补发
    //              SCREEN_INFO（display_daemon.c: CTRL_MSG_SCREEN_INFO 分支），需监听。

    if (!m_producer->pickupDataFds()) {
        qWarning() << "HuskWD: 取不到数据通道 fd";
        m_producer.reset();
        return false;
    }
    qInfo() << "HuskWD: 数据通道 fd 数 =" << m_producer->dataFds().size();

    return true;
}

std::unique_ptr<AbstractEglBackend> HuskWdPlatform::createOpenGLBackend()
{
    // [TODO 阶段2] 实现 HuskWdEglBackend：
    //   - 从 producer 的缓冲环取 dma-buf，用 eglCreateImageKHR(EGL_LINUX_DMA_BUF_EXT) 导入；
    //   - 把 KWin 的 Scene 渲染到该 Image；
    //   - 每帧结束 send DATA_MSG_BUF_READY，等 DATA_MSG_REFRESH_DONE 再复用槽位。
    // 参考实现：app/src/main/cpp/wd/wd_bridge.c 里 consumer 侧的 BufferQueue 槽位语义。
    return nullptr;
}

std::unique_ptr<InputBackend> HuskWdPlatform::createInputBackend()
{
    // [TODO 阶段3] 起一个线程 poll producer->pollMessage()，把 INPUT_EVENT 转成：
    //   INPUT_TYPE_TOUCH          -> touchDown/Motion/Up（单指映射为指针）
    //   INPUT_TYPE_KEY            -> keyboard key（keycode 需做 Linux→Qt 映射）
    //   INPUT_TYPE_POINTER_MOTION -> pointerMotion
    //   INPUT_TYPE_POINTER_BUTTON -> pointerButton
    //   INPUT_TYPE_POINTER_AXIS   -> pointerAxis（注意方向取反，见 RemoteWdInput.kt:81）
    return nullptr;
}

std::unique_ptr<Output> HuskWdPlatform::createOutput()
{
    // [TODO 阶段1] HuskWdOutput：模式集来自 screen_info，物理尺寸可用 DPI 估算；
    //              refresh 由 INPUT_TYPE_DISPLAY_REFRESH 动态更新。
    return nullptr;
}

std::unique_ptr<Screens> HuskWdPlatform::createScreens()
{
    return nullptr;
}

}  // namespace KWin
