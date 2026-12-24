#pragma once

#include <QCheckBox>
#include <QDialog>
#include <QPointer>
#include <functional>

#include "utils/PlatformPermissions.h"

QT_BEGIN_NAMESPACE
class QLabel;
class QPushButton;
class QTimer;
QT_END_NAMESPACE

// @brief
// 录音中发现缺系统权限时的提示窗：说清缺哪一项，不自动消失、不抢焦点、置顶且独立于主窗口（目前只有 macOS 会出现）。
// 与启动时的 PermissionGuideDialog 不同，它只列出这次真正碍事的权限。
class PermissionNotice : public QDialog
{
    Q_OBJECT

public:
    enum Permission {
        Accessibility = 1,
        Microphone = 2,
    };
    Q_DECLARE_FLAGS(Permissions, Permission)

    // 是什么操作碰上了缺权限：话术粘贴与转录无关，文字和按钮不同
    enum class Source { Dictation, Snippet };

    // 系统调用可替换：测试不能依赖本机授权状态，更不能弹系统框、重启进程
    struct System {
        std::function<PlatformPermissions::Status()> accessibilityStatus;
        std::function<PlatformPermissions::Status()> microphoneStatus;
        std::function<void()> promptAccessibility;
        std::function<void()> openAccessibilitySettings;
        std::function<void()> openMicrophoneSettings;
        std::function<void()> relaunch;
        static System platform();
    };

    explicit PermissionNotice(QWidget* parent = nullptr, System system = System::platform());

    // “只看转录”按钮关的就是这个设置页开关，其它开关由 ToggleLink 跟着变、配置由 SettingsBinder 保存
    void setInjectSwitch(QCheckBox* box) { m_injectSwitch = box; }
    // 启动引导挂在这个窗口下：它还开着时不再叠一个提示窗
    void setGuideHost(QWidget* host) { m_guideHost = host; }

    // 报告一项缺失的权限；窗口已开着时并入同一个窗口
    void report(Permission permission, Source source = Source::Dictation);
    Permissions missing() const { return m_missing; }

protected:
    void hideEvent(QHideEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    struct Section {
        QWidget* box = nullptr;
        QLabel* status = nullptr;
        QPushButton* button = nullptr;
        QLabel* description = nullptr;
    };

    void setupUi();
    Section addSection(const QString& name, const QString& title, const QString& description);
    PlatformPermissions::Status status(Permission permission) const;
    void refresh();
    void fitToContent();
    void centerOnCurrentScreen();

    System m_system;
    Permissions m_missing;
    bool m_typingBlocked = false;   // 听写报过缺辅助功能：按听写的情形说明
    Section m_accessibility;
    Section m_microphone;
    QLabel* m_hint = nullptr;
    QLabel* m_summary = nullptr;
    QPushButton* m_viewOnlyBtn = nullptr;
    QPushButton* m_restartBtn = nullptr;
    QTimer* m_pollTimer = nullptr;
    QPointer<QCheckBox> m_injectSwitch;
    QPointer<QWidget> m_guideHost;
    bool m_accessibilityPrompted = false;   // 系统提示框每个进程只弹一次；本窗口与主窗口同寿命
};

Q_DECLARE_OPERATORS_FOR_FLAGS(PermissionNotice::Permissions)
