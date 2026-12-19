/*
 * KWin::Output 子类：把 SCREEN_INFO 变成一个 KWin 输出。
 *
 * ⚠ KWin Output 的虚函数集合在 6.x 内部有调整（6.0 之后 pixelSize/physicalSize/modeSize
 *   的形态变过）。这里按 6.2 写，编译前对照 kwin/src/core/output.h 校正。
 *   阶段 1 只需要它能建出来并报出正确的模式集。
 */
#ifndef HUSKWD_OUTPUT_H
#define HUSKWD_OUTPUT_H

#include <kwin/core/output.h>

#include "huskwd_producer.h"

namespace KWin
{

class HuskWdOutput : public Output
{
    Q_OBJECT

public:
    explicit HuskWdOutput(const HuskWD::ScreenInfo &info);

    QString name() const override;
    QSize pixelSize() const override;
    QSize modeSize() const override;
    QSize physicalSize() const override;
    int refreshRate() const override;
    Transform transform() const override;
    bool isEnabled() const override;

    /// INPUT_TYPE_DISPLAY_REFRESH 到达时调用（协议里是 milli-Hz）。
    void setRefreshRateMhz(uint32_t milliHz);

private:
    QSize m_size;
    int m_refreshHz = 60;
};

}  // namespace KWin

#endif  // HUSKWD_OUTPUT_H
