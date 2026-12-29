#include "MainWin.h"
#include "Application.h"
#include <QDir>
#include "utils/AppLifecycle.h"
#include "utils/AppPaths.h"
#include "utils/Leftovers.h"
#include "utils/SingleInstanceGuard.h"
#include "ui/controls/PermissionGuideDialog.h"

int main(int argc, char *argv[])
{
    Application a(argc, argv);

    SingleInstanceGuard guard(AppPaths::dataDir());
    if (!guard.acquireOrNotifyExisting()) {
        return 0;
    }

    AppLifecycle::installReopen(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("ime_engine"), AppPaths::dataDir());
    // 退出时直接结束进程，没做完的留到这里清理；必须在 MainWin 开始任何下载之前
    if (AppLifecycle::exitsDirectly())
        Leftovers::clean({ AppPaths::sherpaRoot(), AppPaths::translationModelsDir(), AppPaths::eouModelDir(), AppPaths::toolsDir() });

    // 最先连上：别的 aboutToQuit 处理（保存、还原麦克风）里崩溃或卡住，也不能再重开或一直不退
    QObject::connect(&a, &QCoreApplication::aboutToQuit, &a, []() {
        AppLifecycle::disarmReopen();
        AppLifecycle::limitExitTime(8000);
    });

    MainWin w;
    QObject::connect(&guard, &SingleInstanceGuard::anotherInstanceStarted,
                     &w, &MainWin::showCurrentForm);

    // 缺少必需授权时引导授权（目前只有 macOS）；
    if (PermissionGuideDialog::isNeeded()) {
        auto* guide = new PermissionGuideDialog(&w);
        guide->setAttribute(Qt::WA_DeleteOnClose);
        guide->show();
    }

    const int code = a.exec();
    if (AppLifecycle::exitsDirectly()) {
        // 不逐个销毁对象：几十个对象和线程按顺序拆，任何一处顺序不对就会在退出时崩溃
        w.shutDown();
        AppLifecycle::finish(code);
    }
    return code;
}
    