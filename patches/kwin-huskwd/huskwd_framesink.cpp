/*
 * HuskWD 帧接收端实现（阶段 1：CPU 画测试图，最小链路验证）。
 */
#include "huskwd_framesink.h"

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

namespace HuskWD {

namespace {

// 像素格式编号与宿主侧一致：wd/wd_bridge.c 的 PIXEL_FORMAT_ABGR8888 = 1。
constexpr uint32_t kFormatAbgr8888 = 1;

inline uint32_t pack(uint8_t r, uint8_t g, uint8_t b)
{
    // ABGR8888 小端：内存字节序 R,G,B,A
    return (uint32_t(r)) | (uint32_t(g) << 8) | (uint32_t(b) << 16) | (0xFFu << 24);
}

}  // namespace

FrameSink::~FrameSink()
{
    reset();
}

void FrameSink::reset()
{
    for (auto &s : m_slots) {
        if (s.map && s.map != MAP_FAILED)
            ::munmap(s.map, s.mapLen);
        if (s.fd >= 0)
            ::close(s.fd);
    }
    // 只清缓冲槽位。通道（eventfd/fence/shm）的生命周期归 Producer 管，
    // 这里绝不能一起清 —— 否则 attachBuffers() -> reset() 会把 shm 映射掉，
    // 之后 waitForSlot() 永远拿不到槽位号（踩过一次）。
    m_slots.clear();
    m_signals = 0;
}

void FrameSink::bindChannels(int bufReadyEfd, int fenceFd, int shmFd)
{
    m_bufReadyEfd = bufReadyEfd;
    m_fenceFd = fenceFd;
    if (shmFd >= 0) {
        m_shmLen = sizeof(uint32_t);
        void *p = ::mmap(nullptr, m_shmLen, PROT_READ | PROT_WRITE, MAP_SHARED, shmFd, 0);
        m_shmPtr = (p == MAP_FAILED) ? nullptr : static_cast<uint32_t *>(p);
    }
}

bool FrameSink::attachBuffers(std::vector<int> fds, const std::vector<buf_info> &infos)
{
    if (fds.empty() || fds.size() != infos.size())
        return false;

    reset();
    m_slots.reserve(fds.size());
    for (size_t i = 0; i < fds.size(); ++i) {
        BufferSlot s;
        s.fd = fds[i];
        s.info = infos[i];
        m_slots.push_back(s);
    }
    return true;
}

bool FrameSink::mapBuffers()
{
    for (auto &s : m_slots) {
        if (s.fd < 0)
            return false;
        // 槽位总字节 = stride * height + offset（stride 是**行跨距**，不是 width*4，
        // 用错会得到斜条纹，参考 display_daemon.c 里旧尺寸导致花屏的注释）。
        s.mapLen = size_t(s.info.stride) * size_t(s.info.height) + size_t(s.info.offset);
        void *p = ::mmap(nullptr, s.mapLen, PROT_READ | PROT_WRITE, MAP_SHARED, s.fd, 0);
        if (p == MAP_FAILED) {
            s.map = nullptr;
            return false;
        }
        s.map = p;
    }
    return true;
}

const BufferSlot *FrameSink::slot(int i) const
{
    if (i < 0 || size_t(i) >= m_slots.size())
        return nullptr;
    return &m_slots[size_t(i)];
}

int FrameSink::waitForSlot(int timeoutMs)
{
    if (m_bufReadyEfd < 0 || !m_shmPtr)
        return -1;

    pollfd pfd {m_bufReadyEfd, POLLIN, 0};
    if (::poll(&pfd, 1, timeoutMs) <= 0)
        return -1;

    eventfd_t val = 0;
    if (::eventfd_read(m_bufReadyEfd, &val) < 0)
        return -1;

    m_signals += val;
    uint32_t idx = *m_shmPtr;  // 宿主在 eventfd_write 之前写入
    if (idx >= m_slots.size())
        return -1;
    return int(idx);
}

bool FrameSink::drawTestPattern(int slotIndex, uint64_t frameIndex)
{
    const BufferSlot *s = slot(slotIndex);
    if (!s || !s->map)
        return false;

    if (s->info.format != kFormatAbgr8888) {
        // 只实现了 ABGR8888；其它格式（如 RGBX/RGBA）留给阶段 2 用 EGL 处理。
        return false;
    }

    const uint32_t w = s->info.width;
    const uint32_t h = s->info.height;
    const size_t stridePx = size_t(s->info.stride) / 4;
    uint32_t *base = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(s->map) + s->info.offset);

    // 彩条：8 段，SMPTE 风格
    static const uint32_t bars[8] = {
        pack(192, 192, 192), pack(192, 192, 0), pack(0, 192, 192), pack(0, 192, 0),
        pack(192, 0, 192), pack(192, 0, 0), pack(0, 0, 192), pack(16, 16, 16),
    };
    const uint32_t barW = w / 8;
    const uint32_t motionX = uint32_t(frameIndex * 8) % (w ? w : 1);

    for (uint32_t y = 0; y < h; ++y) {
        uint32_t *row = base + size_t(y) * stridePx;
        for (uint32_t x = 0; x < w; ++x) {
            uint32_t v;
            if (y < h / 8) {
                v = bars[(x / (barW ? barW : 1)) % 8];
            } else if (y > h - h / 8) {
                // 底部 1/8 是灰度渐变，用来一眼看出 stride / 位深错位
                uint8_t g = uint8_t((uint64_t(x) * 255) / (w ? w : 1));
                v = pack(g, g, g);
            } else {
                v = pack(24, 24, 28);
            }
            // 移动竖线：证明每帧真的在换内容，不是卡在首帧
            if (x >= motionX && x < motionX + 6)
                v = pack(255, 255, 255);
            row[x] = v;
        }
    }

    // 边框：2px 白框，检查 offset/stride 是否把画面写歪
    for (uint32_t y = 0; y < h; ++y) {
        uint32_t *row = base + size_t(y) * stridePx;
        if (y < 2 || y + 2 >= h) {
            for (uint32_t x = 0; x < w; ++x)
                row[x] = pack(255, 255, 255);
        } else {
            for (uint32_t x = 0; x < 2 && x < w; ++x) {
                row[x] = pack(255, 255, 255);
                row[w - 1 - x] = pack(255, 255, 255);
            }
        }
    }
    return true;
}

bool FrameSink::signalFrameDone(int slotIndex, int fenceFd)
{
    if (m_fenceFd < 0)
        return false;

    // 帧完成消息 = 1 字节（槽位号），fence 走 SCM_RIGHTS，和 refresh_done_ex2() 对齐。
    unsigned char payload = static_cast<unsigned char>(slotIndex & 0xFF);
    iovec iov {&payload, 1};

    union {
        char buf[CMSG_SPACE(sizeof(int))];
        cmsghdr align;
    } cmsg;
    std::memset(&cmsg, 0, sizeof(cmsg));

    msghdr msg {};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    if (fenceFd >= 0) {
        msg.msg_control = cmsg.buf;
        msg.msg_controllen = CMSG_SPACE(sizeof(int));
        cmsghdr *c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        std::memcpy(CMSG_DATA(c), &fenceFd, sizeof(int));
    }

    ssize_t n;
    do {
        n = ::sendmsg(m_fenceFd, &msg, MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);

    if (fenceFd >= 0)
        ::close(fenceFd);  // SCM_RIGHTS 已把 fd 复制给对端

    return n == 1;
}

}  // namespace HuskWD
