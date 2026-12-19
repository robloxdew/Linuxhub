/*
 * HuskWD producer 侧客户端实现。协议依据见 huskwd_producer.h 文件头。
 *
 * 完成度说明（务必先读）：
 *   [已对齐] hello / screen_info / pickup_fds / fds_ready 的握手顺序与帧格式，
 *            与 display_daemon.c 的 handle_new_connection()、try_deliver_fds() 逐条对应。
 *   [已对齐] 数据消息头 data_msg{type,size} 的解析与 INPUT_EVENT 的变长 payload 切分。
 *   [TODO]   缓冲轮转（DATA_MSG_BUF_READY / DATA_MSG_REFRESH_DONE）的归属状态机，
 *            必须与 consumer 侧 wd_bridge.c 的 BufferQueue 槽位语义一起定，阶段 2 补。
 *   [TODO]   gbm 分配与 dma-buf 导出，见 wd/gbm_alloc.c（guest 侧需走 Husk 的 /dev/dri 视图）。
 */
#include "huskwd_producer.h"

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <unistd.h>

namespace HuskWD {

namespace {
constexpr int kMaxFds = MAX_BUFS;
}

Producer::~Producer()
{
    close();
}

void Producer::close()
{
    for (int fd : m_dataFds)
        if (fd >= 0)
            ::close(fd);
    m_dataFds.clear();
    if (m_ctrlFd >= 0) {
        ::close(m_ctrlFd);
        m_ctrlFd = -1;
    }
    m_hasScreen = false;
    m_pendingBufs = 0;
}

bool Producer::connectToDaemon(const std::string &socketPath)
{
    close();
    m_ctrlFd = connect_unix(socketPath.c_str());
    if (m_ctrlFd < 0)
        return false;

    // broker 在 accept 时读取首条 ctrl_msg 判定角色，PRODUCER_HELLO 必须第一条。
    ctrl_msg hello {};
    hello.type = CTRL_MSG_PRODUCER_HELLO;
    hello.size = 0;
    if (send_all(m_ctrlFd, &hello, sizeof(hello)) < 0)
        return false;

    // broker 若已持有 consumer 的 SCREEN_INFO 会立刻推给我们；否则等 CONSUMER_CHANGED。
    return true;
}

bool Producer::recvCtrl(ctrl_msg *hdr, std::vector<uint8_t> *payload, std::vector<int> *fds,
                        int timeoutMs)
{
    pollfd pfd {m_ctrlFd, POLLIN, 0};
    int rc = ::poll(&pfd, 1, timeoutMs);
    if (rc <= 0)
        return false;

    int rawFds[kMaxFds];
    int fdCount = 0;
    if (recv_fds(m_ctrlFd, hdr, sizeof(*hdr), rawFds, kMaxFds, &fdCount) <= 0)
        return false;

    if (payload) {
        payload->assign(hdr->size, 0);
        if (hdr->size > 0 && recv_all(m_ctrlFd, payload->data(), hdr->size) < 0)
            return false;
    }
    if (fds) {
        fds->clear();
        for (int i = 0; i < fdCount; ++i)
            fds->push_back(rawFds[i]);
    } else {
        for (int i = 0; i < fdCount; ++i)
            ::close(rawFds[i]);
    }
    return true;
}

bool Producer::waitForScreenInfo(ScreenInfo *out, int timeoutMs)
{
    if (m_hasScreen) {
        if (out)
            *out = m_screen;
        return true;
    }

    const int deadlineStep = 100;
    int elapsed = 0;
    while (elapsed < timeoutMs) {
        ctrl_msg hdr {};
        std::vector<uint8_t> payload;
        std::vector<int> fds;
        if (!recvCtrl(&hdr, &payload, &fds, deadlineStep)) {
            elapsed += deadlineStep;
            continue;
        }
        for (int fd : fds)
            ::close(fd);

        if (hdr.type == CTRL_MSG_SCREEN_INFO && payload.size() == sizeof(screen_info)) {
            screen_info si {};
            std::memcpy(&si, payload.data(), sizeof(si));
            m_screen.width = si.width;
            m_screen.height = si.height;
            m_screen.format = si.format;
            m_screen.refreshHz = si.refresh;
            m_hasScreen = true;
            if (out)
                *out = m_screen;
            return true;
        }
        // CONSUMER_CHANGED：consumer 换了尺寸/分辨率，broker 会随后补发 screen_info。
        if (hdr.type == CTRL_MSG_CONSUMER_CHANGED) {
            m_hasScreen = false;
        }
    }
    return false;
}

bool Producer::pickupDataFds(int timeoutMs)
{
    if (m_ctrlFd < 0)
        return false;

    ctrl_msg req {};
    req.type = CTRL_MSG_PICKUP_FDS;
    req.size = 0;
    if (send_all(m_ctrlFd, &req, sizeof(req)) < 0)
        return false;

    const int step = 100;
    int elapsed = 0;
    while (elapsed < timeoutMs) {
        ctrl_msg hdr {};
        std::vector<int> fds;
        if (!recvCtrl(&hdr, nullptr, &fds, step)) {
            elapsed += step;
            continue;
        }
        if (hdr.type == CTRL_MSG_FDS_READY && !fds.empty()) {
            m_dataFds = std::move(fds);
            return true;
        }
        for (int fd : fds)
            ::close(fd);
        if (hdr.type == CTRL_MSG_REJECT)
            return false;
    }
    return false;
}

bool Producer::pollMessage(uint32_t *type, std::vector<uint8_t> *payload)
{
    if (m_dataFds.empty())
        return false;

    // 数据通道是 socketpair，生产者这一端通常就是 m_dataFds[0]。
    // [待验证] 若 broker 投递的是多个 fd（每缓冲一条），需要按 BUF_READY 里的 index 选 fd。
    int fd = m_dataFds.front();

    data_msg hdr {};
    // 先窥探是否有完整头部，避免阻塞。
    pollfd pfd {fd, POLLIN, 0};
    if (::poll(&pfd, 1, 0) <= 0)
        return false;

    if (recv_all(fd, &hdr, sizeof(hdr)) < 0)
        return false;

    if (payload) {
        payload->assign(hdr.size, 0);
        if (hdr.size > 0 && recv_all(fd, payload->data(), hdr.size) < 0)
            return false;
    } else if (hdr.size > 0) {
        std::vector<uint8_t> discard(hdr.size);
        if (recv_all(fd, discard.data(), hdr.size) < 0)
            return false;
    }

    if (type)
        *type = hdr.type;
    return true;
}

bool Producer::parseInputEvent(const std::vector<uint8_t> &payload, InputRecord *out)
{
    if (payload.size() < sizeof(InputEvent))
        return false;

    std::memcpy(&out->event, payload.data(), sizeof(InputEvent));
    out->type = out->event.type;

    // 变长 payload：clipboard / text_input 的字节紧跟在 20 字节事件之后。
    size_t extraLen = 0;
    switch (out->type) {
    case INPUT_TYPE_CLIPBOARD:
        extraLen = out->event.clipboard.size;
        break;
    case INPUT_TYPE_TEXT_INPUT:
        extraLen = out->event.text_input.size;
        break;
    default:
        break;
    }
    if (extraLen > payload.size() - sizeof(InputEvent))
        return false;
    out->extra.assign(payload.begin() + sizeof(InputEvent),
                      payload.begin() + sizeof(InputEvent) + extraLen);
    return true;
}

bool Producer::setConsumerVar(uint32_t var, uint32_t value)
{
    if (m_dataFds.empty())
        return false;

    OutputEvent ev {};
    ev.type = OUTPUT_TYPE_SET_CONSUMER_VAR;
    ev.set_consumer_var.var = var;
    ev.set_consumer_var.value = value;

    data_msg hdr {};
    hdr.type = DATA_MSG_OUTPUT_EVENT;
    hdr.size = sizeof(ev);

    std::vector<uint8_t> buf(sizeof(hdr) + sizeof(ev));
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    std::memcpy(buf.data() + sizeof(hdr), &ev, sizeof(ev));
    return send_all(m_dataFds.front(), buf.data(), buf.size()) == 0;
}

bool Producer::requestResource(uint32_t serviceType)
{
    if (m_dataFds.empty())
        return false;

    OutputEvent ev {};
    ev.type = OUTPUT_TYPE_RESOURCES_REQUEST;
    ev.resources_request.type = serviceType;

    data_msg hdr {};
    hdr.type = DATA_MSG_OUTPUT_EVENT;
    hdr.size = sizeof(ev);

    std::vector<uint8_t> buf(sizeof(hdr) + sizeof(ev));
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    std::memcpy(buf.data() + sizeof(hdr), &ev, sizeof(ev));
    return send_all(m_dataFds.front(), buf.data(), buf.size()) == 0;
}

}  // namespace HuskWD
