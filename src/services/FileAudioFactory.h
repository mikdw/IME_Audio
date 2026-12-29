#pragma once

class FileAudio;
class QObject;

// 每个平台一份实现，在 src/platform/ 下：macOS 放进单独的进程，Windows / Linux 在主程序内跑
FileAudio* createFileAudio(QObject* parent);
