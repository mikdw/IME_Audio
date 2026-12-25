#include "utils/ProcessGroup.h"

// 专用翻译服务只在 macOS 上实测过（dedicatedOllamaCli() 在本平台返回空串），这里不做任何事
void startAsGroupLeader(QProcess&) {}
qint64 processStartTime(qint64) { return -1; }
bool processGroupAlive(qint64) { return false; }
void signalProcessGroup(qint64, bool) {}
bool processGroupRuns(qint64, const QString&) { return false; }
