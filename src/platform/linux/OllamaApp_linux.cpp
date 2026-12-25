#include "utils/OllamaApp.h"
#include <QProcess>
#include <QStandardPaths>

namespace {
QString cliPath()
{
    return QStandardPaths::findExecutable(QStringLiteral("ollama"));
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
    const QString cli = cliPath();
    return !cli.isEmpty() && QProcess::startDetached(cli, { QStringLiteral("serve") });
}
