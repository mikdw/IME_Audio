#include "utils/OllamaApp.h"
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

namespace {
QString installDir()
{
    return qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Programs/Ollama");
}

QString cliPath()
{
    const QString name = QStringLiteral("ollama");
    const QString found = QStandardPaths::findExecutable(name);
    // 本进程启动后才装的 Ollama 不在继承来的 PATH 里，所以再查默认安装目录
    return found.isEmpty() ? QStandardPaths::findExecutable(name, { installDir() }) : found;
}
}

bool isOllamaInstalled()
{
    return !cliPath().isEmpty();
}

// 单独起服务只在 macOS 上实测过，本平台保持原行为
QString dedicatedOllamaCli()
{
    return {};
}

bool launchOllama()
{
    const QString app = installDir() + QStringLiteral("/ollama app.exe");
    if (QFileInfo::exists(app)) return QProcess::startDetached(app, {});
    const QString cli = cliPath();
    return !cli.isEmpty() && QProcess::startDetached(cli, { QStringLiteral("serve") });
}
