#ifndef LOGGER_H
#define LOGGER_H

#include <QObject>
#include <QString>
#include <QMutex>
#include <functional>

class Logger :public QObject {
    Q_OBJECT

public:
    static Logger& instance();

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    void setLogPath(const QString& path);
    // 设了就把日志交给它，不再写文件。引擎进程用它把日志送回主程序：两个进程各写同一个文件会互相打断轮换
    void setSink(std::function<void(const QString& level, const QString& message)> sink);
    void log(const QString& level, const QString& message);

signals:
    void newLogEntry(const QString &entry);

private:
    Logger() = default; 
    ~Logger() = default;


    QString m_logPath;
    std::function<void(const QString&, const QString&)> m_sink;
    QMutex m_mutex; 
};



#define LOG_INFO(msg)        Logger::instance().log("INFO",  msg)
#define LOG_ERROR(msg)       Logger::instance().log("ERROR", msg)
#define LOG_WARN(msg)        Logger::instance().log("WARN",  msg)
#define LOG_DEBUG(msg)       Logger::instance().log("DEBUG", msg)


#endif