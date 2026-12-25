#include "utils/OllamaApp.h"
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

namespace {
QString appPath()
{
    for (const QString& dir : { QStringLiteral("/Applications"), QDir::homePath() + QStringLiteral("/Applications") }) {
        const QString path = dir + QStringLiteral("/Ollama.app");
        if (QFileInfo::exists(path)) return path;
    }
    return {};
}

QString cliPath()
{
    const QString name = QStringLiteral("ollama");
    const QString found = QStandardPaths::findExecutable(name);
    // 从 Finder 启动的程序 PATH 里没有 Homebrew 目录
    return found.isEmpty()
        ? QStandardPaths::findExecutable(name, { QStringLiteral("/usr/local/bin"), QStringLiteral("/opt/homebrew/bin") })
        : found;
}
}

bool isOllamaInstalled()
{
    return !appPath().isEmpty() || !cliPath().isEmpty();
}

QString dedicatedOllamaCli()
{
    // 优先用 App 自带的程序：装了 App 的用户，平时跑的服务通常就是它，两边版本一致
    const QString app = appPath();
    if (!app.isEmpty()) {
        const QFileInfo bundled(app + QStringLiteral("/Contents/Resources/ollama"));
        if (bundled.exists() && bundled.isExecutable()) return bundled.absoluteFilePath();
    }
    return cliPath();
}

bool launchOllama()
{
    const QString app = appPath();
    if (!app.isEmpty()) return QProcess::startDetached(QStringLiteral("/usr/bin/open"), { app });
    const QString cli = cliPath();
    return !cli.isEmpty() && QProcess::startDetached(cli, { QStringLiteral("serve") });
}
