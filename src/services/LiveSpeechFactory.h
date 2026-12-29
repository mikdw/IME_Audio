#pragma once

class LiveSpeech;
class QObject;
struct AppConfig;

// 每个平台一份实现，在 src/platform/ 下：macOS 放进单独的进程，Windows / Linux 在主程序内跑。
// config 要比返回的对象活得久
LiveSpeech* createLiveSpeech(const AppConfig& config, QObject* parent);
