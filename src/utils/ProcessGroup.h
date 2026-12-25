#pragma once
#include <QString>
#include <QtTypes>

class QProcess;

// @brief 进程组操作，用来连同子进程一起结束自己起的服务。
// 各平台实现在 src/platform/<os>/ProcessGroup_<os>.*；目前只有 macOS 实测过，其余为空实现。

// start 之前调用：子进程自成一组（组号等于它的 pid）
void startAsGroupLeader(QProcess& process);
// 进程启动时刻（微秒），进程不存在返回 -1；和 pid 一起用来认出是不是同一个进程
qint64 processStartTime(qint64 pid);
bool processGroupAlive(qint64 leader);
// force 为 true 发 SIGKILL，否则 SIGTERM
void signalProcessGroup(qint64 leader, bool force);
// 组里是否有可执行文件名等于 program 的进程
bool processGroupRuns(qint64 leader, const QString& program);
