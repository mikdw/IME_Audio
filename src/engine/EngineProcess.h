#pragma once
#include <QObject>
#include <QPointer>
#include <QStringList>

#include "EngineProtocol.h"

class QProcess;

// @brief 一个正在运行的引擎进程：启动、收发消息、结束。出了事怎么办由使用它的一方决定。
// kill() 之后，旧进程剩下的消息和退出通知都不会再来。
class EngineProcess : public QObject {
    Q_OBJECT
public:
    EngineProcess(QString program, QStringList arguments, QObject* parent = nullptr);
    ~EngineProcess() override;

    void start();
    void send(const EngineProtocol::Message& message);
    void kill();
    qint64 pid() const;
    QString program() const { return m_program; }

    // 不经事件循环，等到有新消息、进程没了或超时；期间收到的照常发出信号
    void wait(int ms);

signals:
    void received(const EngineProtocol::Message& message);
    void gone(const QString& reason);
    void unusable(const QString& reason);   // 启动不了，或版本对不上：重试也没用

private:
    void drain();

    QString m_program;
    QStringList m_arguments;
    QPointer<QProcess> m_process;
    EngineProtocol::Reader m_reader;
};
