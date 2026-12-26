#pragma once
#include <QObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QFile>
#include <QPointer>
#include <QUrl>
#include <QElapsedTimer>
#include <QTimer>
#include <functional>

class Downloader : public QObject
{
    Q_OBJECT
public:
    explicit Downloader(QNetworkAccessManager* nam, QObject* parent = nullptr);
    ~Downloader();

    void start(const QUrl& url, const QString& savePath);
    void cancel();
    bool isRunning() const;

    void setUserAgent(const QByteArray& ua) { m_userAgent = ua; }
    // 0 = 不设超时
    void setStallTimeoutMs(int ms) { m_stallTimeoutMs = ms; }
    // 下载完成、替换目标文件之前的校验：返回空串表示通过，否则作为错误信息，临时文件会被丢弃
    void setVerifier(std::function<QString(const QString& partPath)> verifier) { m_verifier = std::move(verifier); }

signals:
    void progress(const QString& fileName, qint64 received, qint64 total, double speedBytesPerSec);
    void finished(const QString& savePath);
    void error(const QString& errorString);

private slots:
    void onReadyRead();
    void onDownloadProgress(qint64 bytesReceived, qint64 bytesTotal);
    void onFinished();

private:
    static constexpr int kDefaultStallTimeoutMs = 30000;

    void releaseReply();
    void failAndCleanup(const QString& msg);

    QNetworkAccessManager* m_nam;
    // reply 归网络管理器所有：退出时管理器先销毁，reply 跟着没了，裸指针会让析构里的 cancel() 崩溃
    QPointer<QNetworkReply> m_reply;
    QFile m_file;
    QString m_savePath;
    QString m_tmpPath;
    QString m_fileName;

    qint64 m_bytesReceived = 0;
    qint64 m_bytesTotal = -1;

    QByteArray m_userAgent;
    int m_stallTimeoutMs = kDefaultStallTimeoutMs;
    QTimer m_stallTimer;
    std::function<QString(const QString&)> m_verifier;

    QElapsedTimer m_speedTimer;
    qint64 m_bytesAtLastTick = 0;
};