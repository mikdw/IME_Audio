#include "MainWin.h"
#include "Application.h"
#include "utils/AppPaths.h"
#include "utils/SingleInstanceGuard.h"
#include "ui/controls/PermissionGuideDialog.h"

int main(int argc, char *argv[])
{
    Application a(argc, argv);

    SingleInstanceGuard guard(AppPaths::dataDir());
    if (!guard.acquireOrNotifyExisting()) {
        return 0;
    }

    MainWin w;
    QObject::connect(&guard, &SingleInstanceGuard::anotherInstanceStarted,
                     &w, &MainWin::showCurrentForm);

    // 缺少必需授权时引导授权（目前只有 macOS）；
    if (PermissionGuideDialog::isNeeded()) {
        auto* guide = new PermissionGuideDialog(&w);
        guide->setAttribute(Qt::WA_DeleteOnClose);
        guide->show();
    }

    return a.exec();
}
    