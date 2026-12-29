#include "Logger.h"
#include <QDateTime>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>

Logger& Logger::instance() {
    static Logger _instance;
    return _instance;
}

void Logger::setLogPath(const QString& path) {
    QMutexLocker locker(&m_mutex);
    m_logPath = path;
}

void Logger::setSink(std::function<void(const QString&, const QString&)> sink) {
    QMutexLocker locker(&m_mutex);
    m_sink = std::move(sink);
}

void Logger::log(const QString& level, const QString& message) {
    QMutexLocker locker(&m_mutex); 

    if (m_sink) {
        m_sink(level, message);
        return;
    }

    if (m_logPath.isEmpty()) {
        qDebug() << QString("[%1] %2 | %3").arg(QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz"), level, message);
        return;
    }

    constexpr qint64 kMaxLogBytes = 5 * 1024 * 1024;
    if (QFileInfo(m_logPath).size() > kMaxLogBytes) {
        const QString previous = m_logPath + ".1";
        QFile::remove(previous);
        QFile::rename(m_logPath, previous);
    }

    QFile file(m_logPath);
    if (file.open(QIODevice::Append | QIODevice::Text)) {
        QTextStream out(&file);
        out.setEncoding(QStringConverter::Utf8);

        QString timestamp = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz");
        out << timestamp << " | " << level << " | " << message << "\n";

        file.close();
        emit newLogEntry(QString("[%1] %2 | %3").arg(timestamp, level, message));

    } else {
        qWarning() << "Failed to open log file:" << m_logPath;
    }
    
}