/*
 * KWin::Output 子类实现（阶段 1 最小集）。
 * 尺寸来源：broker 转发给 producer 的 SCREEN_INFO（= consumer 侧 SurfaceView 的真实尺寸）。
 */
#include "huskwd_output.h"

namespace KWin
{

HuskWdOutput::HuskWdOutput(const HuskWD::ScreenInfo &info)
    : m_size(int(info.width), int(info.height))
{
    if (info.refreshHz > 0)
        m_refreshHz = int(info.refreshHz);
}

QString HuskWdOutput::name() const
{
    return QStringLiteral("HuskWD-1");
}

QSize HuskWdOutput::pixelSize() const
{
    return m_size;
}

QSize HuskWdOutput::modeSize() const
{
    // 协议目前是单模式单屏；阶段 5 再加多分辨率。
    return m_size;
}

QSize HuskWdOutput::physicalSize() const
{
    // Android 侧拿到的是像素，没有 DPI；按 160dpi 估一个物理尺寸（1px = 1/160 inch）。
    const double dpi = 160.0;
    return QSize(qRound(m_size.width() / dpi * 25.4), qRound(m_size.height() / dpi * 25.4));
}

int HuskWdOutput::refreshRate() const
{
    return m_refreshHz;
}

Transform HuskWdOutput::transform() const
{
    // [TODO 阶段5] 旋转：SurfaceView 旋转时 consumer 会重新发 SCREEN_INFO，
    //              后续应据此改 transform，而不是靠交换长宽。
    return Transform::Normal;
}

bool HuskWdOutput::isEnabled() const
{
    return true;
}

void HuskWdOutput::setRefreshRateMhz(uint32_t milliHz)
{
    if (milliHz == 0)
        return;
    const int hz = int((milliHz + 500) / 1000);
    if (hz > 0 && hz != m_refreshHz) {
        m_refreshHz = hz;
        Q_EMIT modeChanged();  // [待验证] 6.x 里对应信号名/刷新方式
    }
}

}  // namespace KWin
