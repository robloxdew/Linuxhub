/*
 * HuskWD producer 侧客户端实现。协议依据见 huskwd_producer.h 文件头。
 *
 * 完成度：
 *   [对齐] hello / screen_info / pickup_fds / fds_ready 的握手顺序与帧格式
 *   [对齐] 5 个 fd 的槽位语义（display_consumer.c send_hello_fds 注释）
 *   [对齐] BUFS_READY（fds + N*buf_info）、INPUT_EVENT（含变长 payload）
 *   [待验证] 多 host 端（远程编码器）场景下的 fd 数量；当前按 consumer 侧 5 个实现
 */
#include "huskwd_producer.h"

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace HuskWD {

namespace {
constexpr int kMaxFds = MAX_BUFS + 8;  // broker 用 MAX_FDS 投递，这里给足余量
}

Producer::~Producer()
{
    close();
}

void Producer::close()
{
    const int fds[] = {m_bufReadyEfd, m_fenceFd, m_dataFd, m_shmFd, m_audioFd, m_ctrlFd};
    for (int fd : fds)
        if (fd >= 0)
            ::close(fd);
    m_bufReadyEfd = m_fenceFd = m_dataFd = m_shmFd = m_audioFd = m_ctrlFd = -1;
    m_hasScreen = false;
}

bool Producer::connectToDaemon(const std::string &socketPath)
{
    close();
    m_ctrlFd = connect_unix(socketPath.c_str());
    if (m_ctrlFd < 0)
        return false;

    // broker 在 accept 时读首条 ctrl_msg 判定角色，PRODUCER_HELLO 必须是第一条。
    ctrl_msg hello {};
    hello.type = CTRL_MSG_PRODUCER_HELLO;
    hello.size = 0;
    return send_all(m_ctrlFd, &hello, sizeof(hello)) == 0;
}

bool Producer::recvCtrl(ctrl_msg *hdr, std::vector<uint8_t> *payload, std::vector<int> *fds,
                        int timeoutMs)
{
    pollfd pfd {m_ctrlFd, POLLIN, 0};
    if (::poll(&pfd, 1, timeoutMs) <= 0)
        return false;

    int rawFds[kMaxFds];
    int fdCount = 0;
    if (recv_fds(m_ctrlFd, hdr, sizeof(*hdr), rawFds, kMaxFds, &fdCount) <= 0)
        return false;

    if (payload) {
        payload->assign(hdr->size, 0);
        if (hdr->size > 0 && recv_all(m_ctrlFd, payload->data(), hdr->size) < 0) {
            for (int i = 0; i < fdCount; ++i)
                ::close(rawFds[i]);
            return false;
        }
    }
    if (fds) {
        fds->assign(rawFds, rawFds + fdCount);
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

    const int step = 100;
    int elapsed = 0;
    while (elapsed < timeoutMs) {
        ctrl_msg hdr {};
        std::vector<uint8_t> payload;
        std::vector<int> fds;
        if (!recvCtrl(&hdr, &payload, &fds, step)) {
            elapsed += step;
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
        // consumer 换了尺寸：broker 会推进 fallback 并随后补发新的 SCREEN_INFO。
        if (hdr.type == CTRL_MSG_CONSUMER_CHANGED)
            m_hasScreen = false;
    }
    return false;
}

bool Producer::pickupChannels(int timeoutMs)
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
        if (hdr.type == CTRL_MSG_FDS_READY) {
            if (fds.size() < 5) {
                for (int fd : fds)
                    ::close(fd);
                return false;
            }
            m_bufReadyEfd = fds[0];
            m_fenceFd = fds[1];
            m_dataFd = fds[2];
            m_shmFd = fds[3];
            m_audioFd = fds[4];
            // 多余的 fd（未来扩展）直接关掉，避免泄漏
            for (size_t i = 5; i < fds.size(); ++i)
                ::close(fds[i]);
            return true;
        }
        for (int fd : fds)
            ::close(fd);
        if (hdr.type == CTRL_MSG_REJECT)
            return false;
    }
    return false;
}

bool Producer::pollMessage(uint32_t *type, std::vector<uint8_t> *payload,
                           std::vector<int> *fds, int timeoutMs)
{
    if (m_dataFd < 0)
        return false;

    pollfd pfd {m_dataFd, POLLIN, 0};
    if (::poll(&pfd, 1, timeoutMs) <= 0)
        return false;

    // 头 + 可能的 SCM_RIGHTS（BUFS_READY 带 dma-buf fd）必须用 recvmsg 一次收。
    data_msg hdr {};
    union {
        char buf[CMSG_SPACE(sizeof(int) * MAX_BUFS)];
        cmsghdr align;
    } cmsg;
    std::memset(&cmsg, 0, sizeof(cmsg));

    iovec iov {&hdr, sizeof(hdr)};
    msghdr msg {};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cmsg.buf;
    msg.msg_controllen = sizeof(cmsg.buf);

    ssize_t n;
    do {
        n = ::recvmsg(m_dataFd, &msg, MSG_CMSG_CLOEXEC);
    } while (n < 0 && errno == EINTR);
    if (n != ssize_t(sizeof(hdr)))
        return false;

    if (fds) {
        fds->clear();
        for (cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
            if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
                const size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                const int *p = reinterpret_cast<const int *>(CMSG_DATA(c));
                fds->insert(fds->end(), p, p + count);
            }
        }
    } else {
        for (cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
            if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
                const size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                const int *p = reinterpret_cast<const int *>(CMSG_DATA(c));
                for (size_t i = 0; i < count; ++i)
                    ::close(p[i]);
            }
        }
    }

    if (payload) {
        payload->assign(hdr.size, 0);
        if (hdr.size > 0 && recv_all(m_dataFd, payload->data(), hdr.size) < 0)
            return false;
    } else if (hdr.size > 0) {
        std::vector<uint8_t> scratch(hdr.size);
        if (recv_all(m_dataFd, scratch.data(), hdr.size) < 0)
            return false;
    }

    if (type)
        *type = hdr.type;
    return true;
}

bool Producer::parseBufsReady(const std::vector<uint8_t> &payload, std::vector<buf_info> *out)
{
    if (payload.empty() || payload.size() % sizeof(buf_info) != 0)
        return false;
    const size_t n = payload.size() / sizeof(buf_info);
    out->resize(n);
    std::memcpy(out->data(), payload.data(), n * sizeof(buf_info));
    return true;
}

bool Producer::parseInputEvent(const std::vector<uint8_t> &payload, InputRecord *out)
{
    if (payload.size() < sizeof(InputEvent))
        return false;

    std::memcpy(&out->event, payload.data(), sizeof(InputEvent));
    out->type = out->event.type;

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
    if (m_dataFd < 0)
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
    return send_all(m_dataFd, buf.data(), buf.size()) == 0;
}

bool Producer::requestResource(uint32_t serviceType)
{
    if (m_dataFd < 0)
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
    return send_all(m_dataFd, buf.data(), buf.size()) == 0;
}

}  // namespace HuskWD
