#pragma once
#include "ModelLoadCheck.h"
#include "config/AppConfig.h"

// @brief 加载模型前后要查模型表的几个判断和提示。引擎在哪个进程里跑都用同一份。
namespace ModelLoadNotice {

// 设置里选的模型在模型表里有没有；自动识别语言模式的模型由组合决定，总是有
bool modelExists(const AppConfig& config);

// 按这两份设置加载出来的是不是同一套模型
bool sameModel(const AppConfig& a, const AppConfig& b);

// 识别模型加载失败时的提示。repoId 是加载不了的那个模型。
// 要在界面线程调用：启动时的加载早于翻译装好，提前取到的语言名是英文，和设置页上的对不上
ModelLoadCheck::Notice forRecognizer(const AppConfig& config, const QString& repoId, bool cudaFailed);

}
