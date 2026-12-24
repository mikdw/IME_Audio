#include "PermissionNotice.h"

#include <QCheckBox>
#include <QCursor>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

#include "FloatingWindow.h"
#include "PermissionGuideDialog.h"
#include "UiFont.h"
#include "utils/Logger.h"

namespace {
constexpr int kWidth = 460;
}

PermissionNotice::System PermissionNotice::System::platform()
{
    System s;
    s.accessibilityStatus = &PlatformPermissions::accessibilityStatus;
    s.microphoneStatus = &PlatformPermissions::microphoneStatus;
    s.promptAccessibility = []() { PlatformPermissions::requestAccessibility(true); };
    s.openAccessibilitySettings = &PlatformPermissions::openAccessibilitySettings;
    s.openMicrophoneSettings = &PlatformPermissions::openMicrophoneSettings;
    s.relaunch = &PlatformPermissions::relaunchApp;
    return s;
}

PermissionNotice::PermissionNotice(QWidget* parent, System system)
    : QDialog(parent), m_system(std::move(system))
{
    setObjectName(QStringLiteral("permission_notice"));
    // 弹出时用户正在别的软件里打字：置顶但不接受焦点，点按钮也不把焦点抢过来
    setWindowFlags(Qt::Tool | Qt::CustomizeWindowHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint
                   | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_ShowWithoutActivating);
    // macOS 上 Tool 窗口在应用失去焦点时会被系统隐藏
#ifdef Q_OS_MACOS
    setAttribute(Qt::WA_MacAlwaysShowToolWindow);
#endif
    FloatingWindow::keepForegroundOnClick(this);
    // 主窗口收在托盘时关掉本窗口不能把整个程序带退出
    setAttribute(Qt::WA_QuitOnClose, false);
    setupUi();

    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(PermissionGuideDialog::kPollMs);
    connect(m_pollTimer, &QTimer::timeout, this, &PermissionNotice::refresh);
}

void PermissionNotice::setupUi()
{
    setWindowTitle(tr("Permission Required"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(14);

    auto* intro = new QLabel(tr("ImeAudio is missing a system permission:"), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    // 说明文字随来源变化，在 refresh() 里填
    m_accessibility = addSection(QStringLiteral("accessibility"), tr("Accessibility"), {});
    m_hint = new QLabel(PermissionGuideDialog::staleEntryHint(), m_accessibility.box);
    m_hint->setObjectName(QStringLiteral("accessibility_hint"));
    m_hint->setWordWrap(true);
    m_hint->setForegroundRole(QPalette::PlaceholderText);
    m_accessibility.box->layout()->addWidget(m_hint);

    m_microphone = addSection(QStringLiteral("microphone"), tr("Microphone"),
        tr("Without it no sound can be recorded, so nothing is transcribed."));

    m_summary = new QLabel(tr("All set. Restart ImeAudio to apply the permissions."), this);
    m_summary->setObjectName(QStringLiteral("summary_label"));
    m_summary->setWordWrap(true);
    layout->addWidget(m_summary);

    // 这句按钮文字很长，单独占一行，大字号下才不会把窗口撑出屏幕
    m_viewOnlyBtn = new QPushButton(tr("Only view the transcript, don't type into other apps"), this);
    m_viewOnlyBtn->setObjectName(QStringLiteral("view_only_btn"));
    layout->addWidget(m_viewOnlyBtn);

    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    m_restartBtn = new QPushButton(tr("Restart Now"), this);
    m_restartBtn->setObjectName(QStringLiteral("restart_btn"));
    auto* closeBtn = new QPushButton(tr("Close"), this);
    closeBtn->setObjectName(QStringLiteral("close_btn"));
    buttons->addWidget(m_restartBtn);
    buttons->addWidget(closeBtn);
    layout->addLayout(buttons);

    connect(closeBtn, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_restartBtn, &QPushButton::clicked, this, [this]() { m_system.relaunch(); });
    connect(m_viewOnlyBtn, &QPushButton::clicked, this, [this]() {
        LOG_INFO("PermissionNotice: typing into other apps switched off by user");
        if (m_injectSwitch) m_injectSwitch->setChecked(false);
        accept();
    });
    connect(m_accessibility.button, &QPushButton::clicked, this, [this]() {
        // 第一次顺带走系统提示：只有它会把本应用加进辅助功能列表
        if (!m_accessibilityPrompted) {
            m_accessibilityPrompted = true;
            m_system.promptAccessibility();
        }
        m_system.openAccessibilitySettings();
    });
    connect(m_microphone.button, &QPushButton::clicked, this, [this]() { m_system.openMicrophoneSettings(); });
}

PermissionNotice::Section PermissionNotice::addSection(const QString& name, const QString& title,
                                                       const QString& description)
{
    Section s;
    s.box = new QWidget(this);
    s.box->setObjectName(name + QStringLiteral("_section"));
    auto* column = new QVBoxLayout(s.box);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(6);

    auto* row = new QHBoxLayout;
    auto* titleLabel = new QLabel(title, s.box);
    // 主题 QSS 会盖掉 setFont，加粗用富文本
    titleLabel->setText(QStringLiteral("<b>%1</b>").arg(title.toHtmlEscaped()));
    s.status = new QLabel(s.box);
    s.status->setObjectName(name + QStringLiteral("_status"));
    s.button = new QPushButton(tr("Open System Settings"), s.box);
    s.button->setObjectName(name + QStringLiteral("_settings_btn"));
    row->addWidget(titleLabel);
    row->addWidget(s.status);
    row->addStretch();
    row->addWidget(s.button);
    column->addLayout(row);

    s.description = new QLabel(description, s.box);
    s.description->setObjectName(name + QStringLiteral("_description"));
    s.description->setWordWrap(true);
    column->addWidget(s.description);

    static_cast<QVBoxLayout*>(layout())->addWidget(s.box);
    return s;
}

PlatformPermissions::Status PermissionNotice::status(Permission permission) const
{
    return permission == Accessibility ? m_system.accessibilityStatus() : m_system.microphoneStatus();
}

void PermissionNotice::report(Permission permission, Source source)
{
    // Windows / Linux 是 NotRequired：永远走不到弹窗
    if (PermissionGuideDialog::isReady(status(permission))) return;
    if (m_guideHost) {
        auto* guide = m_guideHost->findChild<PermissionGuideDialog*>();
        if (guide && guide->isVisible()) {
            LOG_DEBUG("PermissionNotice: startup guide still open, not showing a second window");
            guide->raise();
            return;
        }
    }

    m_missing |= permission;
    if (permission == Accessibility && source == Source::Dictation) m_typingBlocked = true;
    const bool wasVisible = isVisible();
    refresh();
    if (!wasVisible) {
        LOG_INFO(QString("PermissionNotice: shown, missing=%1").arg(int(m_missing.toInt())));
        centerOnCurrentScreen();
        show();
        m_pollTimer->start();
    }
    raise();
}

void PermissionNotice::refresh()
{
    const auto update = [this](const Section& section, Permission permission) {
        const bool listed = m_missing.testFlag(permission);
        section.box->setVisible(listed);
        if (!listed) return true;
        const PlatformPermissions::Status s = status(permission);
        const bool ready = PermissionGuideDialog::isReady(s);
        PermissionGuideDialog::setStatus(section.status, s);
        section.button->setVisible(!ready);
        return ready;
    };
    m_accessibility.description->setText(m_typingBlocked
        ? tr("Without it the text cannot be typed into other apps. Transcription continues and the text is on "
             "the Live Transcript page; the latest sentence is also left on the clipboard.")
        : tr("Without it the snippet cannot be pasted into other apps. It is left on the clipboard for you to "
             "paste with Command+V (only the last part of a snippet with several parts)."));
    const bool accessibilityReady = update(m_accessibility, Accessibility);
    const bool microphoneReady = update(m_microphone, Microphone);
    const bool allReady = accessibilityReady && microphoneReady;

    m_hint->setVisible(!accessibilityReady);
    // “只看转录”关的是听写注入，对话术粘贴没有意义
    m_viewOnlyBtn->setVisible(!accessibilityReady && m_typingBlocked);
    m_summary->setVisible(allReady);
    m_restartBtn->setVisible(allReady);
    fitToContent();
}

// 自动换行的文字要先定宽才算得出高度
void PermissionNotice::fitToContent()
{
    int width = UiFont::px(kWidth);
    if (const QScreen* s = screen()) width = std::min(width, s->availableGeometry().width());
    layout()->invalidate();
    width = std::max(width, layout()->totalMinimumSize().width());
    layout()->activate();
    const int height = layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(width)
                                                     : layout()->totalSizeHint().height();
    if (size() != QSize(width, height)) setFixedSize(width, height);
}

void PermissionNotice::centerOnCurrentScreen()
{
    const QScreen* target = QGuiApplication::screenAt(QCursor::pos());
    if (!target) target = QGuiApplication::primaryScreen();
    if (!target) return;
    const QRect area = target->availableGeometry();
    move(area.center() - QPoint(width() / 2, height() / 2));
}

// 本窗口建好后一直复用，换语言时要重写文字；内容都是静态的，整个重建比逐个改写更不容易漏
void PermissionNotice::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange) {
        qDeleteAll(findChildren<QWidget*>(Qt::FindDirectChildrenOnly));
        delete layout();
        setupUi();
        // 窗口开着时新加的控件要等下一轮事件才显示，而算窗口大小时隐藏的控件不占位置
        for (QWidget* w : findChildren<QWidget*>()) w->show();
        refresh();
    }
    QDialog::changeEvent(event);
}

void PermissionNotice::hideEvent(QHideEvent* event)
{
    QDialog::hideEvent(event);
    if (event->spontaneous()) return;   // 系统把应用整个隐藏时窗口还算开着
    m_pollTimer->stop();
    m_missing = {};
    m_typingBlocked = false;
}
