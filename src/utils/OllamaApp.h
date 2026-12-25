#pragma once
#include <QString>

// @brief 本机 Ollama 的安装检测与启动，各平台实现在 src/platform/<os>/OllamaApp_<os>.*
bool isOllamaInstalled();
// 只负责拉起进程；服务是否就绪由调用方轮询
bool launchOllama();
// 可用来单独起服务的 ollama 程序路径；空串表示本平台不启用专用翻译服务
QString dedicatedOllamaCli();
