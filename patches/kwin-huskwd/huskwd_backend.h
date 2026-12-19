/*
 * KWin 平台后端（HuskWD）。
 *
 * 对应 Mutter 侧的 MetaBackend（--wd）。KWin 的等价接口是 KWin::Platform：
 *   KWin::Platform
 *     ├─ createOpenGLBackend()  -> KWin::AbstractEglBackend 子类（渲染到 dma-buf）
 *     ├─ createOutput()         -> KWin::Output 子类（尺寸来自 SCREEN_INFO）
 *     └─ createInputBackend()   -> KWin 的 InputBackend（读 Anland INPUT_EVENT）
 *
 * ⚠ KWin 的 platform plugin 属于私有 API，跨 6.x 小版本会变。本文件按 Plasma 6.2
 *   的头文件形状写骨架，实际编译前必须对照目标版本的 kwin/src/core/platform.h 校正，
 *   详见 README.md「版本锁」一节。
 */
#ifndef HUSKWD_PLATFORM_H
#define HUSKWD_PLATFORM_H

#include <kwin/core/platform.h>

#include <memory>

#include "huskwd_producer.h"

namespace KWin
{

class HuskWdPlatform : public Platform
{
    Q_OBJECT

public:
    HuskWdPlatform();
    ~HuskWdPlatform() override;

    bool initialize() override;
    std::unique_ptr<AbstractEglBackend> createOpenGLBackend() override;
    std::unique_ptr<InputBackend> createInputBackend() override;
    std::unique_ptr<Output> createOutput() override;
    std::unique_ptr<Screens> createScreens() override;

    HuskWD::Producer *producer() const { return m_producer.get(); }

private:
    std::unique_ptr<HuskWD::Producer> m_producer;
    QString m_socketPath;
};

}  // namespace KWin

#endif  // HUSKWD_PLATFORM_H
