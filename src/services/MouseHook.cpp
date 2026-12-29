#include "MouseHook.h"

#include <QMetaObject>
#include <chrono>
#include <uiohook.h>

#include "utils/Background.h"
#include "utils/Logger.h"

namespace {
// libuiohook 的回调是不带用户数据的 C 函数指针，只能经全局指针找回对象；
// 全进程同时只有一个钩子线程（hook_run 本身也是全局单例），所以一个指针够用
std::atomic<MouseHook*> g_hook { nullptr };

void dispatch(uiohook_event* const event)
{
    const bool pressed = event->type == EVENT_MOUSE_PRESSED;
    if (!pressed && event->type != EVENT_MOUSE_RELEASED) return;

    const int button = event->data.mouse.button;
    if (button != MOUSE_BUTTON1) return;

    MouseHook* hook = g_hook.load();
    if (!hook) return;
    // 异常不能穿过 libuiohook 的 C 代码
    Background::guarded("mouse button", [&]() {
        QMetaObject::invokeMethod(hook, [hook, pressed, button]() {
            if (pressed) emit hook->buttonPressed(button);
            else emit hook->buttonReleased(button);
        }, Qt::QueuedConnection);
    });
}
}

MouseHook::MouseHook(QObject* parent)
    : QObject(parent)
{
}

MouseHook::~MouseHook()
{
    stop();
}

QString MouseHook::describeError(int code)
{
    switch (code) {
    case UIOHOOK_ERROR_AXAPI_DISABLED:
        return QStringLiteral("需要在“系统设置 → 隐私与安全性 → 辅助功能”里允许本程序，授权后请重新打开程序");
    case UIOHOOK_ERROR_X_OPEN_DISPLAY:
    case UIOHOOK_ERROR_X_RECORD_NOT_FOUND:
        return QStringLiteral("无法连接 X11 显示服务；Wayland 桌面不支持全局鼠标监听");
    case UIOHOOK_ERROR_SET_WINDOWS_HOOK_EX:
    case UIOHOOK_ERROR_GET_MODULE_HANDLE:
        return QStringLiteral("系统拒绝安装鼠标钩子（可能被安全软件拦截）");
    default:
        return QStringLiteral("鼠标钩子启动失败，错误码 0x%1").arg(code, 0, 16);
    }
}

void MouseHook::start()
{
    if (m_running.exchange(true)) return;
    // 上一次因失败自行退出的线程还没回收：给 joinable 的 std::thread 赋值会直接 terminate
    if (m_thread.joinable()) m_thread.join();
    g_hook = this;
    hook_set_dispatch_proc(&dispatch);
    m_thread = Background::createNativeThread("mouse hook", [this]() { run(); });
}

void MouseHook::run()
{
    LOG_INFO("Mouse hook starting");
    const int status = hook_run();   // 阻塞直到 hook_stop
    LOG_INFO(QString("Mouse hook exited, status=%1").arg(status));
    m_running = false;
    if (status != UIOHOOK_SUCCESS) {
        MouseHook* self = this;
        QMetaObject::invokeMethod(self, [self, status]() { emit self->failed(status); }, Qt::QueuedConnection);
    }
}

void MouseHook::stop()
{
    if (!m_thread.joinable()) return;
    // 线程刚启动、还没进入 hook_run 时 hook_stop 会失败，所以隔一会儿重发直到线程真的退出
    for (int i = 0; i < 100 && m_running.load(); ++i) {
        hook_stop();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (m_running.load()) {
        // 2 秒还没退出：join 会把界面线程一起卡死，宁可放弃这个线程
        LOG_WARN("Mouse hook thread did not stop in time, detaching");
        m_thread.detach();
    } else {
        m_thread.join();
    }
    m_running = false;
    g_hook = nullptr;
}
