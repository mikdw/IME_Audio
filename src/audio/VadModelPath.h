#pragma once
#include <QFile>

#include "config/AppConfig.h"
#include "utils/AppPaths.h"

// 用户指定的 VAD 模型不在了，就用随软件附带的
inline QString vadModelPath(const AppConfig& config)
{
    return QFile::exists(config.sherpa.vadPath) ? config.sherpa.vadPath : AppPaths::vadModelFile();
}
