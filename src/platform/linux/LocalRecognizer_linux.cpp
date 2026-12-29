#include "sherpa/LocalRecognizerFactory.h"
#include "sherpa/SherpaManager.h"

// 引擎仍在主程序里运行：独立进程目前只在 macOS 上验证过
LocalRecognizer* createLocalRecognizer(QObject* parent)
{
    return new SherpaManager(parent);
}
