#pragma once
#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>

// @brief 文件转录的前半段：解码、（可选）分离人声、按停顿切段。一次做一个文件，
// 调用在界面线程，信号也回到界面线程。
class FileAudio : public QObject {
    Q_OBJECT
public:
    static constexpr int kSampleRate = 16000;

    enum class Stage { Decoding, Separating, Segmenting };

    struct Job {
        QString path;
        QByteArray pcm;          // 不为空时已经解好码（16 kHz 单声道），只切段
        bool separate = false;
        QString modelPath;       // 人声分离模型
        QString vocalsPath;      // 分离出的人声写到这里
        int threads = 1;
        bool useCuda = false;
        QString vadPath;
        int voiceThreshold = 500;
    };

    // 位置是文件里的采样序号；pcm 两端多带一点，begin / end 只算说话的部分
    struct Segment {
        QByteArray pcm;
        qint64 begin = 0;
        qint64 end = 0;
    };

    using QObject::QObject;

    // 不能时由调用方自己解码，把结果放进 Job::pcm
    virtual bool canDecode() const = 0;
    virtual void start(const Job& job) = 0;
    // 之后 finished 仍会来一次，可能带着错误
    virtual void cancel() = 0;

signals:
    void progressed(FileAudio::Stage stage, int done, int total);
    // 人声已写好；之后就算失败，这个文件也是完整的
    void vocalsReady(const QString& path);
    void finished(const QList<FileAudio::Segment>& segments, const QString& error);
};
