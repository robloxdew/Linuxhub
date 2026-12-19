/*
 * huskwd_smoketest —— 阶段 1 的验收工具（不需要 KWin，也不需要 Android 侧改代码）。
 *
 * 作用：假装自己是 producer（就是 mutter --wd 的角色），走完整链路：
 *   connect → PRODUCER_HELLO → SCREEN_INFO → PICKUP_FDS → BUFS_READY
 *   → 等宿主 select_dmabuf → 往 dma-buf 里画彩条 + 移动竖线 → 回 frame-done
 *
 * 用法（在设备上的 Ubuntu 容器里、LinuxHub 已经打开桌面时）：
 *   HUSK_WD_SOCKET=/path/to/wdsock ./huskwd_smoketest -n 120
 *
 * 通过标准：
 *   - 打印出 screen WxH，且与屏幕一致；
 *   - 收到 BUFS_READY，槽位数 >= 2；
 *   - 连续收到 select 信号并成功回 frame-done（说明宿主的 BufferQueue 在正常轮转）；
 *   - Android 侧看到彩条在动，底部灰阶渐变没有斜纹（stride 正确）。
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

#include "huskwd_framesink.h"
#include "huskwd_producer.h"

int main(int argc, char **argv)
{
    int maxFrames = 60;
    const char *socketPath = ::getenv("HUSK_WD_SOCKET");
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "-n") && i + 1 < argc)
            maxFrames = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "-s") && i + 1 < argc)
            socketPath = argv[++i];
    }
    if (!socketPath || !*socketPath) {
        std::fprintf(stderr, "需要 HUSK_WD_SOCKET 或 -s <socket 路径>\n");
        return 2;
    }

    HuskWD::Producer producer;
    if (!producer.connectToDaemon(socketPath)) {
        std::fprintf(stderr, "连接失败: %s\n", socketPath);
        return 1;
    }
    std::printf("已连接 broker，等待 SCREEN_INFO...\n");

    HuskWD::ScreenInfo info;
    if (!producer.waitForScreenInfo(&info, 5000)) {
        std::fprintf(stderr, "等不到 SCREEN_INFO（宿主 consumer 未起来？）\n");
        return 1;
    }
    std::printf("screen: %ux%u fmt=%u refresh=%u\n", info.width, info.height, info.format,
                info.refreshHz);

    if (!producer.pickupChannels(5000)) {
        std::fprintf(stderr, "PICKUP_FDS 失败\n");
        return 1;
    }
    std::printf("通道就绪: buf_ready=%d fence=%d data=%d shm=%d audio=%d\n",
                producer.bufReadyEfd(), producer.fenceFd(), producer.dataFd(),
                producer.shmFd(), producer.audioFd());

    HuskWD::FrameSink sink;
    sink.bindChannels(producer.bufReadyEfd(), producer.fenceFd(), producer.shmFd());

    bool haveBuffers = false;
    int frames = 0;
    int inputEvents = 0;

    while (frames < maxFrames) {
        uint32_t type = 0;
        std::vector<uint8_t> payload;
        std::vector<int> fds;
        if (producer.pollMessage(&type, &payload, &fds, 100)) {
            if (type == DATA_MSG_BUFS_READY) {
                std::vector<buf_info> infos;
                if (!HuskWD::Producer::parseBufsReady(payload, &infos)) {
                    std::fprintf(stderr, "BUFS_READY 解析失败 (%zu 字节)\n", payload.size());
                    return 1;
                }
                std::printf("BUFS_READY: %zu 个槽位, 首个 %ux%u stride=%u fmt=%u, 收到 %zu 个 fd\n",
                            infos.size(), infos[0].width, infos[0].height, infos[0].stride,
                            infos[0].format, fds.size());
                if (!sink.attachBuffers(std::move(fds), infos) || !sink.mapBuffers()) {
                    std::fprintf(stderr, "挂载/映射 dma-buf 失败\n");
                    return 1;
                }
                haveBuffers = true;
            } else if (type == DATA_MSG_INPUT_EVENT) {
                HuskWD::InputRecord rec;
                if (HuskWD::Producer::parseInputEvent(payload, &rec)) {
                    ++inputEvents;
                    if (inputEvents <= 5)
                        std::printf("input type=%u\n", rec.type);
                }
            }
            for (int fd : fds)
                ::close(fd);  // 非 BUFS_READY 的消息不该带 fd
        }

        if (!haveBuffers)
            continue;

        int slot = sink.waitForSlot(200);
        if (slot < 0)
            continue;

        if (!sink.drawTestPattern(slot, uint64_t(frames))) {
            std::fprintf(stderr, "画第 %d 帧失败（槽位 %d，格式不支持的画法？）\n", frames, slot);
            return 1;
        }
        if (!sink.signalFrameDone(slot)) {
            std::fprintf(stderr, "回 frame-done 失败\n");
            return 1;
        }
        ++frames;
        if (frames % 30 == 0)
            std::printf("已提交 %d 帧\n", frames);
    }

    std::printf("结束：%d 帧，%d 条输入事件\n", frames, inputEvents);
    return 0;
}
