#pragma once
#include <QObject>
#include <QString>
#include <QThreadPool>
#include <atomic>
#include <vector>

struct SherpaOnnxOfflineTts;

// @brief sherpa-onnx 离线语音合成。独占一条后台线程，请求串行；只缓存当前音色的模型。
//        走纯 C 接口（Linux 上 C++ 封装有 ABI 问题），不含 TTS 的运行库（目前 macOS、Linux 用的）会发 failed
class SherpaTtsEngine : public QObject {
    Q_OBJECT
public:
    struct Request {
        QString modelDir;
        QString text;
        int speaker = 0;
        float speed = 1.0f;
        qint64 tag = -1;    // 随结果信号带回，调用方据此对上是哪一句
    };

    explicit SherpaTtsEngine(QObject* parent = nullptr);
    // 这个平台用的 sherpa 包含不含语音合成
    static bool isSupported();
    ~SherpaTtsEngine() override;

    void synthesize(const Request& request);
    // 丢弃排队中和正在合成的请求，它们不再发信号
    void cancel();
    // 排在已有请求之后释放模型，下次合成时自动重新加载
    void releaseModel();

signals:
    // 每合成完一句就发一次；samples 为空表示这个请求的音频已全部发完
    void synthesized(qint64 tag, const std::vector<float>& samples, int sampleRate, int speakerCount);
    void failed(qint64 tag, const QString& cause);
    // 音色文件坏了，这一句没读出来；不再另发 failed。下次合成会重新加载，重装之后不用重启
    void voiceDamaged(qint64 tag, const QString& modelDir);
    // 这个音色读出了声音：之前判为坏的也不算坏了（用户可能自己换回了好文件）
    void voiceWorks(const QString& modelDir);

private:
    enum class LoadResult { Ready, Damaged, Rejected };
    LoadResult load(const QString& modelDir);
    void unload();
    void run(const Request& request, quint64 generation);

    QThreadPool m_pool;
    std::atomic<quint64> m_generation{ 0 };
    // 以下两项只在合成线程里读写
    const SherpaOnnxOfflineTts* m_tts = nullptr;
    QString m_loadedDir;
};
