/*
 * HuskWD producer 侧客户端（KWin 平台插件使用）。
 *
 * 协议依据：
 *   app/src/main/cpp/wdproto/common/protocol.h
 *   app/src/main/cpp/wdproto/libdisplay_daemon/display_daemon.c（broker 握手）
 *   app/src/main/cpp/wdproto/libdisplay_consumer/display_consumer.c（fd 槽位语义）
 *
 * fd 槽位顺序（**权威定义**在 display_consumer.c 的 send_hello_fds() 注释里）：
 *   { 0: buf_ready(efd), 1: fence(stream), 2: data(stream), 3: shm(memfd uint32), 4: audio(SEQPACKET) }
 *   方向：data = 宿主→guest（输入事件、BUFS_READY）；fence = guest→宿主（每帧一条）；
 *         buf_ready = 宿主→guest 的节拍（写了 shm 里的槽位号后 +1）。
 *
 * 本文件不依赖 KWin / Mutter，只依赖 wdproto/common/，目标是被两边共用。
 * GPL-3.0。
 */
#ifndef HUSKWD_PRODUCER_H
#define HUSKWD_PRODUCER_H

#include <cstdint>
#include <string>
#include <vector>

#include "common/protocol.h"
// wdproto 的 socket 工具是 C 代码，C++ 侧必须按 C 链接，否则链接期符号对不上。
extern "C" {
#include "common/socket_utils.h"
}

namespace HuskWD {

struct ScreenInfo {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    uint32_t refreshHz = 0;
};

struct InputRecord {
    uint32_t type = 0;
    InputEvent event {};
    std::vector<uint8_t> extra;  ///< clipboard / text_input 的变长数据
};

class Producer {
public:
    Producer() = default;
    ~Producer();

    Producer(const Producer &) = delete;
    Producer &operator=(const Producer &) = delete;

    /// 连接 broker（HUSK_WD_SOCKET），发 PRODUCER_HELLO。
    bool connectToDaemon(const std::string &socketPath);

    /// 等 SCREEN_INFO。broker 的顺序约束：先 screen_info，再 FDS_READY。
    bool waitForScreenInfo(ScreenInfo *out, int timeoutMs = 3000);

    /// 向 broker 要 5 个 fd（PICKUP_FDS → FDS_READY + SCM_RIGHTS）。
    /// 拿到后按槽位语义存起来，用下面几个访问器取。
    bool pickupChannels(int timeoutMs = 3000);

    int bufReadyEfd() const { return m_bufReadyEfd; }
    int fenceFd() const { return m_fenceFd; }
    int dataFd() const { return m_dataFd; }
    int shmFd() const { return m_shmFd; }
    int audioFd() const { return m_audioFd; }
    bool channelsReady() const { return m_dataFd >= 0 && m_fenceFd >= 0; }

    /// 从 data 通道读一条消息（timeoutMs 控制阻塞；0 = 立即返回）。
    /// dma-buf 的 fd 随 BUFS_READY 的 **消息头** 用 SCM_RIGHTS 送来，所以这里必须用
    /// recvmsg 收头，fds 通过 fds 参数返回（调用方接管所有权）。payload 再用 recv 读。
    bool pollMessage(uint32_t *type, std::vector<uint8_t> *payload, std::vector<int> *fds,
                     int timeoutMs = 0);

    /// 解析 DATA_MSG_BUFS_READY：payload = N * buf_info。
    static bool parseBufsReady(const std::vector<uint8_t> &payload, std::vector<buf_info> *out);

    /// 解析 INPUT_EVENT（含 clipboard / text_input 的变长 payload）。
    static bool parseInputEvent(const std::vector<uint8_t> &payload, InputRecord *out);

    /// 上报 consumer 侧运行时开关（OUTPUT_TYPE_SET_CONSUMER_VAR）。
    bool setConsumerVar(uint32_t var, uint32_t value);

    /// 索要一个宿主服务 fd（如相机，SERVICE_TYPE_CAMERA）。
    bool requestResource(uint32_t serviceType);

    void close();

private:
    int m_ctrlFd = -1;
    int m_bufReadyEfd = -1;
    int m_fenceFd = -1;
    int m_dataFd = -1;
    int m_shmFd = -1;
    int m_audioFd = -1;
    ScreenInfo m_screen;
    bool m_hasScreen = false;

    bool recvCtrl(ctrl_msg *hdr, std::vector<uint8_t> *payload, std::vector<int> *fds,
                  int timeoutMs);

public:
    const ScreenInfo &screen() const { return m_screen; }
};

}  // namespace HuskWD

#endif  // HUSKWD_PRODUCER_H
