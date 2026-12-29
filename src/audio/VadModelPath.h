#pragma once
#include <QFile>

#include "config/AppConfig.h"
#include "utils/AppPaths.h"

// 用户指定的 VAD 模型不在了，就用随软件附带的。
// 配置里的路径是读配置时解析的，模型可能是之后才下载好的，所以每次用都重新解析
inline QString vadModelPath(const AppConfig& config)
{
    return QFile::exists(config.sherpa.vadPath) ? config.sherpa.vadPath : AppPaths::vadModelFile();
}
