#pragma once
#include <QObject>
#include <QSet>
#include <QString>
#include "TtsVoices.h"

class DownloadManager;
class QNetworkAccessManager;
class QThread;

// @brief 音色按需下载解压。一次只装一个，其余排队
class TtsVoiceInstaller : public QObject {
    Q_OBJECT
public:
    explicit TtsVoiceInstaller(QNetworkAccessManager* nam, QObject* parent = nullptr);
    ~TtsVoiceInstaller() override;

    // 换掉存放音色的目录，供测试隔离用；为空则恢复默认
    static void setVoicesRoot(const QString& dir);
    static QString voiceDir(const QString& id);
    static bool isInstalled(const QString& id);
    // 解压并装到 target，返回失败原因，成功则为空。没装成时 target 里原有的文件不动，不留半成品。阻塞，须放工作线程
    static QString unpack(const QString& archive, const QString& target);

    // 装着但朗读时发现文件坏了的，也算要下载：界面上靠它重新显示下载按钮
    bool needsDownload(const QString& id) const { return !isInstalled(id) || m_damaged.contains(id); }
    // 返回状态变没变
    bool setDamaged(const QString& id, bool damaged);

    bool isBusy() const { return !m_busyId.isEmpty(); }
    bool isPending(const QString& id) const;
    QString busyId() const { return m_busyId; }
    void install(const TtsVoice& voice);

signals:
    void progress(int percent);   // -1 表示正在解压
    void finished(const QString& id, bool ok, const QString& cause);

private:
    void extract(const QString& archive);
    void finish(bool ok, const QString& cause);

    DownloadManager* m_downloads = nullptr;
    QThread* m_unpacker = nullptr;
    QString m_busyId;
    QList<TtsVoice> m_queue;
    QSet<QString> m_damaged;
};
