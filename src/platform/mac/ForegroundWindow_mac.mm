#include "services/ForegroundWindow.h"

#import <AppKit/AppKit.h>
#include <QGuiApplication>
#include <objc/message.h>

#include "utils/Logger.h"

namespace ForegroundWindow {

// macOS 没有跨应用的窗口句柄概念，记住前台应用的 pid，还焦点时激活该应用
Handle current() {
    NSRunningApplication* app = [[NSWorkspace sharedWorkspace] frontmostApplication];
    return app ? static_cast<Handle>(app.processIdentifier) : 0;
}

bool restore(Handle handle) {
    if (!handle) return false;
    NSRunningApplication* app = [NSRunningApplication runningApplicationWithProcessIdentifier:static_cast<pid_t>(handle)];
    if (!app) return false;
    return [app activateWithOptions:NSApplicationActivateIgnoringOtherApps];
}

bool bringToFront(quintptr) {
    [NSApp activateIgnoringOtherApps:YES];
    return true;
}

bool isMouseButtonDown() {
    return ([NSEvent pressedMouseButtons] & 0x3) != 0;   // bit0 左键，bit1 右键
}

void keepForegroundOnClick(quintptr winId) {
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) return;
    NSWindow* window = reinterpret_cast<NSView*>(winId).window;
    if (![window isKindOfClass:[NSPanel class]]) return;
    window.styleMask |= NSWindowStyleMaskNonactivatingPanel;
    // 这个样式只有创建窗口时带上才会通知窗口服务器，而窗口由 Qt 创建；补发通知只有这个私有方法
    const SEL prevent = NSSelectorFromString(@"_setPreventsActivation:");
    if ([window respondsToSelector:prevent])
        reinterpret_cast<void (*)(id, SEL, BOOL)>(objc_msgSend)(window, prevent, YES);
    else
        LOG_WARN("Clicking a floating window may activate the app: _setPreventsActivation: is unavailable");
}

}
