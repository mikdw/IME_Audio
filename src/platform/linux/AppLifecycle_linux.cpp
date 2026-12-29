#include "utils/AppLifecycle.h"

#include <cstdlib>

// 这个平台暂不启用自动重开，退出流程也照旧，见 AppLifecycle.h
namespace AppLifecycle {

bool exitsDirectly() { return false; }
void installReopen(const QString&, const QString&) {}
void setActivity(int) {}
void disarmReopen() {}
void limitExitTime(int) {}
void killChildren() {}
void keepClipboard(const char*) {}
void finish(int code) { std::exit(code); }

} // namespace AppLifecycle
