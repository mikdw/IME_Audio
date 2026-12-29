#pragma once
#include <QMetaType>
#include <QStringList>

#include "sherpa/GpuVariant.h"
#include "workflow_interfaces.h"

// @brief 界面层用的本地识别接口：在 ISherpaRecognizer 之上多出卸载、忙闲和加载提示。
// 两个实现：SherpaManager 在本进程里跑引擎；EngineRecognizer 把引擎放进单独的进程（目前只有 macOS）
class LocalRecognizer : public ISherpaRecognizer {
    Q_OBJECT
public:
    explicit LocalRecognizer(QObject* parent = nullptr) : ISherpaRecognizer(parent) {}

    // 同一句两次弄崩引擎时 utteranceTranscribed 带的错误：只有这一句不行，后面的可以接着识别
    static QString skippedError() { return QStringLiteral("这一句两次让识别引擎出错，已跳过"); }

    virtual void unloadModel() = 0;
    virtual QStringList loadedRepoIds() const = 0;   // 自动识别语言模式下还有外语专用模型
    virtual bool isBusy() const = 0;
    virtual int pendingCount() const = 0;

signals:
    void loadFailed(const QString& title, const QString& cause);
    void loadProviderResolved(const GpuLoadResult& result);
};
