/*
 * HuskWD producer 侧客户端（KWin 平台插件使用）。
 *
 * 对应上游 Anland 显示协议：app/src/main/cpp/wdproto/common/protocol.h
 * 与 broker 实现：app/src/main/cpp/wdproto/libdisplay_daemon/display_daemon.c
 *
 * 设计约束：
 *   - 本文件不依赖 KWin、不依赖 Mutter，只依赖 wdproto/common/ 的 C 代码，
 *     目标是将来能被 Mutter（--wd）和 KWin 插件同时链接。
 *   - 所有协议常量、结构体布局必须与 protocol.h 逐字一致，禁止本地复制一份改。
 *
 * GPL-3.0（与上游 Anland 组件一致）。
 */
#ifndef HUSKWD_PRODUCER_H
#define HUSKWD_PRODUCER_H

#include <cstdint>
#include <string>
#include <vector>

#include "common/protocol.h"
#include "common/socket_utils.h"

namespace HuskWD {

struct ScreenInfo {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    uint32_t refreshHz = 0;
};

/// 一条来自 Android 侧的输入事件（不含变长 payload，payload 走 popClipboard 等接口）。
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

    /// 阻塞等待 SCREEN_INFO。broker 的顺序约束：先 screen_info，再 FDS_READY。
    bool waitForScreenInfo(ScreenInfo *out, int timeoutMs = 3000);

    /// 向 broker 要数据通道的 fd 环（PICKUP_FDS → FDS_READY + SCM_RIGHTS）。
    bool pickupDataFds(int timeoutMs = 3000);

    /// 数据通道上的 fd（socketpair），用于提交缓冲与接收输入。
    const std::vector<int> &dataFds() const { return m_dataFds; }

    /// 非阻塞读一条数据消息；返回 false 表示当前没有可读消息。
    bool pollMessage(uint32_t *type, std::vector<uint8_t> *payload);

    /// 把一条 INPUT_EVENT 解析成 InputRecord（含变长 payload）。
    static bool parseInputEvent(const std::vector<uint8_t> &payload, InputRecord *out);

    /// 上报抖动/刷新率等 consumer 侧运行时开关（OUTPUT_TYPE_SET_CONSUMER_VAR）。
    bool setConsumerVar(uint32_t var, uint32_t value);

    /// 向 Android 侧索要一个服务 fd（如相机），等待 INPUT_TYPE_RESOURCE。
    bool requestResource(uint32_t serviceType);

    int controlFd() const { return m_ctrlFd; }

    void close();

private:
    int m_ctrlFd = -1;
    std::vector<int> m_dataFds;
    ScreenInfo m_screen;
    bool m_hasScreen = false;
    /// 缓冲区归属表：BUF_READY / REFRESH_DONE 的轮转状态，阶段 2 填。
    int m_pendingBufs = 0;

    bool recvCtrl(ctrl_msg *hdr, std::vector<uint8_t> *payload, std::vector<int> *fds,
                  int timeoutMs);
};

}  // namespace HuskWD

#endif  // HUSKWD_PRODUCER_H
