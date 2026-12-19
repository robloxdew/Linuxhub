/*
 * HuskWD 帧接收端（producer 侧的“上屏”半部分）：接住宿主推过来的 dma-buf 环，
 * 按宿主的选择信号渲染，再把“这一帧画完了”回给宿主。
 *
 * 时序（依据 wdproto/libdisplay_consumer/display_consumer.c）：
 *
 *   consumer: push_dmabufs(fds, buf_info[])  ->  DATA_MSG_BUFS_READY（含 dma-buf fd）
 *   consumer: select_dmabuf(idx)             ->  *shm = idx;  buf_ready_efd +1
 *   producer: eventfd 读到计数 -> 读 shm 得 idx -> 往第 idx 个 buffer 里画
 *   producer: signalFrameDone(idx, fence)    ->  fence 通道 1 字节 = idx（可带 SCM_RIGHTS fence）
 *
 * 缓冲**由宿主（Android 侧）分配并推过来**，guest 侧不做 gbm 分配 —— 这点和
 * mutter --wd 的实现一致，也是阶段 1 能只靠 mmap 出画面的原因。
 *
 * GPL-3.0（与上游 Anland 组件一致）。
 */
#ifndef HUSKWD_FRAMESINK_H
#define HUSKWD_FRAMESINK_H

#include <cstdint>
#include <vector>

#include "common/protocol.h"

namespace HuskWD {

struct BufferSlot {
    int fd = -1;
    buf_info info {};
    void *map = nullptr;
    size_t mapLen = 0;
};

class FrameSink {
public:
    FrameSink() = default;
    ~FrameSink();

    FrameSink(const FrameSink &) = delete;
    FrameSink &operator=(const FrameSink &) = delete;

    /// 装上一组宿主推来的 dma-buf。fds 的所有权转交本对象。
    bool attachBuffers(std::vector<int> fds, const std::vector<buf_info> &infos);

    /// 把每个槽位 mmap 到本进程（阶段 1 用 CPU 画测试图；阶段 2 换成 EGL 导入）。
    bool mapBuffers();

    /// 阻塞等宿主的选择信号；返回槽位下标，超时/断链返回 -1。
    int waitForSlot(int timeoutMs);

    /// 在指定槽位画一帧测试图（彩条 + 移动竖线 + 分辨率刻度），返回 false 表示槽位无效。
    bool drawTestPattern(int slot, uint64_t frameIndex);

    /// 告诉宿主这一帧已完成；fenceFd >= 0 时随消息带走（调用方不再持有）。
    bool signalFrameDone(int slot, int fenceFd = -1);

    /// 宿主换尺寸/换 consumer 时重建缓冲。
    void reset();

    size_t count() const { return m_slots.size(); }
    const BufferSlot *slot(int i) const;

private:
    std::vector<BufferSlot> m_slots;
    int m_bufReadyEfd = -1;
    int m_fenceFd = -1;
    volatile uint32_t *m_shmPtr = nullptr;
    size_t m_shmLen = 0;
    uint64_t m_signals = 0;

public:
    /// 由 Producer 在 pickupDataFds 之后注入 fd 槽位（顺序见 display_consumer.c send_hello_fds）。
    void bindChannels(int bufReadyEfd, int fenceFd, int shmFd);
};

}  // namespace HuskWD

#endif  // HUSKWD_FRAMESINK_H
