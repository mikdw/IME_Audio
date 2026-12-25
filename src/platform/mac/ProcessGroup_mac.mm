#include "utils/ProcessGroup.h"
#include <QFileInfo>
#include <QProcess>
#include <cerrno>
#include <csignal>
#include <libproc.h>
#include <unistd.h>
#include <vector>

void startAsGroupLeader(QProcess& process)
{
    process.setChildProcessModifier([] { ::setpgid(0, 0); });
}

qint64 processStartTime(qint64 pid)
{
    if (pid <= 0) return -1;
    proc_bsdinfo info{};
    if (proc_pidinfo(static_cast<int>(pid), PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != sizeof(info)) return -1;
    return static_cast<qint64>(info.pbi_start_tvsec) * 1000000 + static_cast<qint64>(info.pbi_start_tvusec);
}

// leader <= 1 一律拒绝：kill(0) / kill(-1) 会波及自己所在的组乃至全部进程
bool processGroupAlive(qint64 leader)
{
    if (leader <= 1) return false;
    return ::kill(static_cast<pid_t>(-leader), 0) == 0 || errno == EPERM;
}

void signalProcessGroup(qint64 leader, bool force)
{
    if (leader <= 1) return;
    ::kill(static_cast<pid_t>(-leader), force ? SIGKILL : SIGTERM);
}

bool processGroupRuns(qint64 leader, const QString& program)
{
    if (leader <= 1) return false;
    std::vector<pid_t> pids(256);
    const int count = proc_listpgrppids(static_cast<pid_t>(leader), pids.data(),
                                        static_cast<int>(pids.size() * sizeof(pid_t)));
    for (int i = 0; i < count && i < static_cast<int>(pids.size()); ++i) {
        char path[PROC_PIDPATHINFO_MAXSIZE] = {};
        if (pids[i] > 0 && proc_pidpath(pids[i], path, sizeof(path)) > 0
            && QFileInfo(QString::fromUtf8(path)).fileName() == program)
            return true;
    }
    return false;
}
