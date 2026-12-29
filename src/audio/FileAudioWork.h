#pragma once
#include <atomic>
#include <functional>

#include "services/interfaces/file_audio.h"

// @brief 真正解码、分离、切段的地方：同步阻塞，在后台线程或引擎进程里调用。
namespace FileAudioWork {

struct Events {
    // 每完成一点就报一次（解码、切段最多一秒一次）；主程序靠它判断有没有卡住
    std::function<void(FileAudio::Stage stage, int done, int total)> progress;
    std::function<void()> vocalsWritten;
    std::function<void(const FileAudio::Segment& segment)> segment;
};

// 返回给用户看的错误，空表示成功
QString run(const FileAudio::Job& job, const std::atomic_bool& cancel, const Events& events);

}
