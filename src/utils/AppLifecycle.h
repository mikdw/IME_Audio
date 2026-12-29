#pragma once

#include <QString>

// @brief 崩溃后自动重开、退出时直接结束进程。各平台实现在 src/platform/<os>/AppLifecycle_<os>.*；
// 目前只有 macOS 启用，其余平台是空实现，照旧崩溃即退出、退出时逐个销毁对象。
namespace AppLifecycle {

// 退出时是否走 finish 直接结束进程
bool exitsDirectly();

// 崩溃的那一刻启动 helper，由它等本进程结束后重新打开软件。平时没有常驻的守护进程，不占内存
void installReopen(const QString& helper, const QString& dataDir);
// 在录什么（CrashHistory::Activity 的组合）；崩溃时来不及查，所以变化时就记下
void setActivity(int activity);
// 已经在退出：这之后出错不再重开
void disarmReopen();

// 退出超过 ms 毫秒还没结束就强行结束进程
void limitExitTime(int ms);
// 结束本进程起的、还在跑的子进程，连同它们的子进程
void killChildren();
// 复制的内容平时是等别人粘贴时才交出去的，直接结束进程就没了；这里先真正写进剪贴板。
// 只能在剪贴板内容归本软件时调用；pasteboardName 只给测试用，空 = 系统剪贴板
void keepClipboard(const char* pasteboardName = nullptr);
[[noreturn]] void finish(int code);

} // namespace AppLifecycle
