#pragma once

#include <QDateTime>
#include <QString>
#include <optional>

// @brief 主程序崩溃的本地记录：<数据目录>/crashes/。引擎程序（负责重开）和主程序（负责提示、存报告）共用，只依赖 Qt Core。
class CrashHistory {
public:
    // 崩溃那一刻在录什么，重开后据此决定要不要给“继续录音”
    enum Activity { Idle = 0, Dictating = 1, Listening = 2 };   // 两路可以同时录，按位组合

    struct Crash {
        QDateTime time;
        int activity = Idle;
    };

    static constexpr int kMaxReopens = 3;
    static constexpr int kReopenWindowSec = 10 * 60;
    static constexpr int kMaxRecords = 10;

    explicit CrashHistory(const QString& dataDir);

    // 记下一次崩溃；返回要不要重新打开软件（短时间内反复崩溃就不再打开）
    bool add(const Crash& crash);
    // 还没告诉过用户的最近一次崩溃；取过一次就不再返回
    std::optional<Crash> takeUnreported();

    // 把系统的崩溃报告存进这次崩溃的记录；报告要过几秒才生成，还没有时返回 false，稍后再试
    bool saveReport(const Crash& crash, const QString& reportsDir, const QString& program) const;
    // 存下当时的日志末尾（文件名不变），并只留最近几次的记录
    bool saveLog(const Crash& crash, const QString& logFile) const;

    QString dir() const { return m_dir; }
    bool hasRecords() const;

private:
    QString recordDir(const Crash& crash) const;

    QString m_dir;
};
