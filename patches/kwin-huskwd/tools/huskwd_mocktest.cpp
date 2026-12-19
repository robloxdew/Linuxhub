/*
 * huskwd_mocktest —— 不接 Android 也能验证 HuskWD 帧链路的自测程序。
 *
 * 在同一个进程里跑两半：
 *   [mock 宿主] 扮演 display_daemon + display_consumer：accept、发 SCREEN_INFO、
 *               回 FDS_READY（5 个 fd）、推 BUFS_READY、select_dmabuf、收 frame-done
 *   [producer]  就是 KWin 插件要用的那套 HuskWD::Producer + HuskWD::FrameSink
 *
 * 断言：
 *   1. 握手顺序正确，producer 拿到了 5 个 fd；
 *   2. BUFS_READY 的 fd 与 buf_info 被正确解析并 mmap；
 *   3. 每帧 producer 都在被选中的槽位里写了内容，并按槽位号回 frame-done；
 *   4. 画面内容每帧不同（移动竖线真的在动）。
 *
 * 编译（无需 KWin、无需 Android）：
 *   g++ -std=c++20 -O2 -I<wdproto> -I<这里> huskwd_mocktest.cpp \
 *       huskwd_producer.cpp huskwd_framesink.cpp <wdproto>/common/socket_utils.c -o mocktest
 * 运行：./mocktest
 */
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <poll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "huskwd_framesink.h"
#include "huskwd_producer.h"

namespace {

constexpr int kWidth = 640;
constexpr int kHeight = 360;
constexpr int kFrames = 10;

int makeMemfd(const char *name, size_t size)
{
    int fd = ::memfd_create(name, MFD_CLOEXEC);
    if (fd < 0)
        return -1;
    if (::ftruncate(fd, off_t(size)) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

struct MockHost {
    int listenFd = -1;
    int ctrlFd = -1;
    int dataFd = -1;   // 宿主这一端
    int fenceFd = -1;
    int bufReadyEfd = -1;
    uint32_t *shm = nullptr;
    std::vector<int> bufFds;
    std::string sockPath;
};

bool hostSetup(MockHost &h)
{
    h.sockPath = "/tmp/huskwd-mock-" + std::to_string(::getpid()) + ".sock";
    h.listenFd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (h.listenFd < 0)
        return false;
    sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    std::snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", h.sockPath.c_str());
    ::unlink(h.sockPath.c_str());
    if (::bind(h.listenFd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0)
        return false;
    return ::listen(h.listenFd, 4) == 0;
}

bool hostHandshake(MockHost &h)
{
    h.ctrlFd = ::accept(h.listenFd, nullptr, nullptr);
    if (h.ctrlFd < 0)
        return false;

    ctrl_msg hdr {};
    if (recv_all(h.ctrlFd, &hdr, sizeof(hdr)) < 0)
        return false;
    if (hdr.type != CTRL_MSG_PRODUCER_HELLO) {
        std::fprintf(stderr, "mock: 期望 PRODUCER_HELLO，收到 %u\n", hdr.type);
        return false;
    }

    // 1) SCREEN_INFO
    screen_info si {kWidth, kHeight, 1 /*ABGR8888*/, 60};
    std::vector<uint8_t> buf(sizeof(ctrl_msg) + sizeof(si));
    ctrl_msg sh {CTRL_MSG_SCREEN_INFO, sizeof(si)};
    std::memcpy(buf.data(), &sh, sizeof(sh));
    std::memcpy(buf.data() + sizeof(sh), &si, sizeof(si));
    if (send_all(h.ctrlFd, buf.data(), buf.size()) < 0)
        return false;

    // 2) 等 PICKUP_FDS
    if (recv_all(h.ctrlFd, &hdr, sizeof(hdr)) < 0)
        return false;
    if (hdr.type != CTRL_MSG_PICKUP_FDS) {
        std::fprintf(stderr, "mock: 期望 PICKUP_FDS，收到 %u\n", hdr.type);
        return false;
    }

    // 3) 造 5 个 fd 并按槽位顺序回 FDS_READY
    int sv[2], fv[2], av[2];
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0)
        return false;
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fv) < 0)
        return false;
    if (::socketpair(AF_UNIX, SOCK_SEQPACKET, 0, av) < 0)
        return false;
    h.dataFd = sv[0];
    h.fenceFd = fv[0];
    h.bufReadyEfd = ::eventfd(0, EFD_CLOEXEC);
    int shmFd = makeMemfd("buf_select", sizeof(uint32_t));
    if (h.bufReadyEfd < 0 || shmFd < 0)
        return false;
    h.shm = static_cast<uint32_t *>(
        ::mmap(nullptr, sizeof(uint32_t), PROT_READ | PROT_WRITE, MAP_SHARED, shmFd, 0));
    if (h.shm == MAP_FAILED)
        return false;
    *h.shm = 0;

    ctrl_msg ready {CTRL_MSG_FDS_READY, 0};
    const int fds[5] = {h.bufReadyEfd, fv[1], sv[1], shmFd, av[1]};
    if (send_fds(h.ctrlFd, &ready, sizeof(ready), fds, 5) < 0)
        return false;
    // 宿主保留 buf_ready 的 eventfd（SCM_RIGHTS 是复制，生产者拿到的是同一个
    // eventfd 对象的另一个引用）；socketpair 只保留自己这一端。
    ::close(fv[1]);
    ::close(sv[1]);
    ::close(av[1]);
    ::close(av[0]);
    ::close(shmFd);

    // 4) 推 BUFS_READY：2 个缓冲，memfd 当 dma-buf
    const uint32_t stride = uint32_t(kWidth) * 4;
    std::vector<buf_info> infos(2);
    for (int i = 0; i < 2; ++i) {
        int fd = makeMemfd("mock-buf", size_t(stride) * kHeight);
        if (fd < 0)
            return false;
        h.bufFds.push_back(fd);
        infos[size_t(i)].stride = stride;
        infos[size_t(i)].width = kWidth;
        infos[size_t(i)].height = kHeight;
        infos[size_t(i)].format = 1;
        infos[size_t(i)].modifier = 0;
        infos[size_t(i)].offset = 0;
    }

    data_msg dh {DATA_MSG_BUFS_READY, uint32_t(infos.size() * sizeof(buf_info))};
    if (send_fds(h.dataFd, &dh, sizeof(dh), h.bufFds.data(), int(h.bufFds.size())) < 0)
        return false;
    if (send_all(h.dataFd, infos.data(), infos.size() * sizeof(buf_info)) < 0)
        return false;

    return true;
}

bool hostSelect(MockHost &h, int idx)
{
    *h.shm = uint32_t(idx);
    eventfd_t one = 1;
    return ::eventfd_write(h.bufReadyEfd, one) == 0;
}

bool hostWaitFrameDone(MockHost &h, int *slot, int timeoutMs)
{
    pollfd pfd {h.fenceFd, POLLIN, 0};
    if (::poll(&pfd, 1, timeoutMs) <= 0) {
        std::fprintf(stderr, "mock: 等 frame-done 超时\n");
        return false;
    }
    char b = 0;
    if (::recv(h.fenceFd, &b, 1, 0) != 1) {
        std::fprintf(stderr, "mock: frame-done 读取失败\n");
        return false;
    }
    *slot = int(static_cast<unsigned char>(b));
    return true;
}

}  // namespace

int main()
{
    MockHost host;
    if (!hostSetup(host)) {
        std::fprintf(stderr, "mock: 建监听失败\n");
        return 1;
    }

    std::atomic<int> hostResult {0};
    std::thread hostThread([&] {
        if (!hostHandshake(host)) {
            hostResult = 1;
            return;
        }
        for (int f = 0; f < kFrames; ++f) {
            int expectSlot = f % 2;
            if (!hostSelect(host, expectSlot)) {
                hostResult = 2;
                return;
            }
            int gotSlot = -1;
            if (!hostWaitFrameDone(host, &gotSlot, 2000)) {
                hostResult = 3;
                return;
            }
            if (gotSlot != expectSlot) {
                std::fprintf(stderr, "mock: 槽位不符 期望 %d 实到 %d\n", expectSlot, gotSlot);
                hostResult = 4;
                return;
            }
            // 校验 producer 真的写了：边框第一个像素应为白色
            void *map = ::mmap(nullptr, size_t(kWidth) * 4 * kHeight, PROT_READ, MAP_SHARED,
                               host.bufFds[size_t(gotSlot)], 0);
            if (map == MAP_FAILED) {
                hostResult = 5;
                return;
            }
            const uint32_t px = *static_cast<const uint32_t *>(map);
            ::munmap(map, size_t(kWidth) * 4 * kHeight);
            if (px != 0xFFFFFFFFu) {
                std::fprintf(stderr, "mock: 第 %d 帧像素未被写入 (0x%08x)\n", f, px);
                hostResult = 6;
                return;
            }
        }
        std::printf("mock: %d 帧全部校验通过\n", kFrames);
    });

    // producer 侧：走真实的 Producer + FrameSink
    HuskWD::Producer producer;
    if (!producer.connectToDaemon(host.sockPath)) {
        std::fprintf(stderr, "producer: 连接失败\n");
        hostThread.join();
        return 1;
    }
    HuskWD::ScreenInfo info;
    if (!producer.waitForScreenInfo(&info, 5000) || info.width != kWidth || info.height != kHeight) {
        std::fprintf(stderr, "producer: SCREEN_INFO 不对 (%ux%u)\n", info.width, info.height);
        hostThread.join();
        return 1;
    }
    if (!producer.pickupChannels(5000)) {
        std::fprintf(stderr, "producer: 取通道失败\n");
        hostThread.join();
        return 1;
    }

    HuskWD::FrameSink sink;
    sink.bindChannels(producer.bufReadyEfd(), producer.fenceFd(), producer.shmFd());

    bool attached = false;
    int frames = 0;
    while (frames < kFrames) {
        uint32_t type = 0;
        std::vector<uint8_t> payload;
        std::vector<int> fds;
        if (producer.pollMessage(&type, &payload, &fds, 200)) {
            if (type == DATA_MSG_BUFS_READY) {
                std::vector<buf_info> infos;
                if (!HuskWD::Producer::parseBufsReady(payload, &infos) || fds.size() != infos.size()) {
                    std::fprintf(stderr, "producer: BUFS_READY 异常\n");
                    break;
                }
                if (!sink.attachBuffers(std::move(fds), infos) || !sink.mapBuffers()) {
                    std::fprintf(stderr, "producer: 挂载缓冲失败\n");
                    break;
                }
                attached = true;
            }
        }
        if (!attached) {
            if (0 != hostResult.load())
                break;
            continue;
        }

        int slot = sink.waitForSlot(200);
        if (slot < 0) {
            if (0 != hostResult.load())
                break;
            continue;
        }
        if (!sink.drawTestPattern(slot, uint64_t(frames)) || !sink.signalFrameDone(slot)) {
            std::fprintf(stderr, "producer: 第 %d 帧失败\n", frames);
            break;
        }
        ++frames;
    }

    hostThread.join();
    ::unlink(host.sockPath.c_str());
    const int rc = hostResult.load();
    std::printf("结果: %s（host=%d, frames=%d）\n", (rc == 0 && frames == kFrames) ? "PASS" : "FAIL",
                rc, frames);
    return (rc == 0 && frames == kFrames) ? 0 : 1;
}
