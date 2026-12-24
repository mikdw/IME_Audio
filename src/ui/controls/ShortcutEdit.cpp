#include "ShortcutEdit.h"

#include <QFocusEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QPainter>
#include <algorithm>

#include "qhotkey.h"
#include "utils/Logger.h"
#include "UiFont.h"

namespace {

constexpr int kHeight = 30;
constexpr int kCapHeight = 22;
constexpr int kCapPadding = 8;
constexpr int kPlusWidth = 14;
constexpr int kTightSpacing = 3, kTightPadding = 4;   // 放不下加号时键帽之间的间隔、键帽里的留白
constexpr int kClearSize = 18;
constexpr int kMargin = 8;
constexpr int kGap = 6;
constexpr Qt::KeyboardModifiers kModifierMask =
    Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier;

// Qt 在 macOS 上把 Ctrl 映射为 ⌘、Meta 映射为 ⌃，标签按平台显示，存储仍用 Qt 语义
#ifdef Q_OS_MACOS
const QString kCtrlName = QStringLiteral("⌘ Cmd");
const QString kShiftName = QStringLiteral("⇧ Shift");
const QString kAltName = QStringLiteral("⌥ Option");
const QString kMetaName = QStringLiteral("⌃ Control");
#else
const QString kCtrlName = QStringLiteral("Ctrl");
const QString kShiftName = QStringLiteral("Shift");
const QString kAltName = QStringLiteral("Alt");
const QString kMetaName = QStringLiteral("Win");
#endif

bool isModifierKey(int key) {
    return key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt || key == Qt::Key_Meta
        || key == Qt::Key_AltGr || key == Qt::Key_Super_L || key == Qt::Key_Super_R
        || key == Qt::Key_CapsLock || key == Qt::Key_NumLock || key == Qt::Key_ScrollLock;
}

// 修饰键自身对应的标志位：有的平台/场景下修饰键按下事件的 modifiers() 不含它自己，
// 只靠 modifiers() 会漏掉刚按下的那个键
Qt::KeyboardModifier flagForKey(int key) {
    switch (key) {
    case Qt::Key_Control: return Qt::ControlModifier;
    case Qt::Key_Shift: return Qt::ShiftModifier;
    case Qt::Key_Alt: return Qt::AltModifier;
    case Qt::Key_Meta: case Qt::Key_Super_L: case Qt::Key_Super_R: return Qt::MetaModifier;
    default: return Qt::NoModifier;
    }
}

}  // namespace

void StatusIndicator::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(m_color);
    p.drawEllipse(rect().adjusted(1, 1, -1, -1));
}

ShortcutEdit::ShortcutEdit(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("shortcut_edit"));
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    refreshToolTip();
    connect(UiFont::notifier(), &UiFont::Notifier::changed, this, [this]() {
        updateGeometry();
        update();
    });
}

ShortcutEdit::~ShortcutEdit()
{
    unregisterHotkey();
}

QString ShortcutEdit::getShortCut() const
{
    return formatShortcut(m_parts);
}

void ShortcutEdit::setShortCut(const QString& shortcut)
{
    if (m_recording) stopRecording(false);

    m_parts = parseShortcut(shortcut);
    // 只有修饰键或按键不受支持的历史配置没有有效组合键，显示成「未设置」，和实际注册结果一致
    const QString normalised = formatShortcut(m_parts);
    if (normalised.isEmpty()) m_parts = ShortcutParts();

    // 用规范化后的字符串注册，历史配置里的 "Win" 别名才能被 QKeySequence 认出
    registerGlobalHotkey(normalised);
    update();
}

void ShortcutEdit::setClearable(bool on)
{
    m_clearable = on;
    refreshToolTip();
    update();
}

QSize ShortcutEdit::sizeHint() const
{
    return QSize(UiFont::px(260), UiFont::px(kHeight));
}

QSize ShortcutEdit::minimumSizeHint() const
{
    return QSize(UiFont::px(170), UiFont::px(kHeight));
}

QStringList ShortcutEdit::captionsFor(const ShortcutParts& parts) const
{
    QStringList caps;
    if (parts.ctrl) caps << kCtrlName;
    if (parts.shift) caps << kShiftName;
    if (parts.alt) caps << kAltName;
    if (parts.meta) caps << kMetaName;
    if (!parts.key.isEmpty()) caps << parts.key;
    return caps;
}

int ShortcutEdit::captionsWidth(const CaptionLayout& layout) const
{
    const QFontMetrics fm(font());
    int width = 0;
    for (const QString& caption : layout.captions) {
        width += qMax(UiFont::px(kCapHeight), fm.horizontalAdvance(caption) + layout.padding * 2);
    }
    return width + layout.spacing * std::max<int>(0, int(layout.captions.size()) - 1);
}

// 大字号、三四个修饰键时放不下：先只留符号（⌘ Cmd → ⌘，只有 mac 的名称带符号），再去掉中间的加号、收窄键帽
ShortcutEdit::CaptionLayout ShortcutEdit::captionLayout() const
{
    CaptionLayout result{ captionsFor(shownParts()), UiFont::px(kPlusWidth), true, kCapPadding };
    int available = (canClear() ? clearRect().left() - kGap : width() - kMargin) - kMargin;
    if (m_recording) available -= UiFont::px(kPlusWidth) + UiFont::px(kCapHeight);
    else if (m_conflict) available -= QFontMetrics(font()).horizontalAdvance(tr("Already in use")) + kGap;
    if (captionsWidth(result) <= available) return result;
    for (QString& caption : result.captions) {
        if (caption == kCtrlName || caption == kShiftName || caption == kAltName || caption == kMetaName) {
            caption = caption.section(QLatin1Char(' '), 0, 0);
        }
    }
    if (captionsWidth(result) <= available) return result;
    result.spacing = kTightSpacing;
    result.showPlus = false;
    if (captionsWidth(result) > available) result.padding = kTightPadding;
    return result;
}

ShortcutParts ShortcutEdit::shownParts() const
{
    if (!m_recording) return m_parts;
    ShortcutParts held;
    held.ctrl = m_held.testFlag(Qt::ControlModifier);
    held.shift = m_held.testFlag(Qt::ShiftModifier);
    held.alt = m_held.testFlag(Qt::AltModifier);
    held.meta = m_held.testFlag(Qt::MetaModifier);
    return held;
}

QRect ShortcutEdit::clearRect() const
{
    return QRect(width() - kMargin - kClearSize, (height() - kClearSize) / 2, kClearSize, kClearSize);
}

void ShortcutEdit::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (!isEnabled()) p.setOpacity(0.5);

    const QPalette& pal = palette();
    const QColor kConflictColor(QStringLiteral("#ef4444"));

    // 边框：录制中用高亮色，被占用用红色（固定语义色），聚焦时描边稍深
    QColor border = pal.color(QPalette::Mid);
    qreal borderWidth = 1;
    if (m_recording) {
        border = pal.color(QPalette::Highlight);
        borderWidth = 1.5;
    } else if (m_conflict) {
        border = kConflictColor;
        borderWidth = 1.5;
    } else if (hasFocus()) {
        border = pal.color(QPalette::Highlight);
    }
    p.setPen(QPen(border, borderWidth));
    p.setBrush(m_fieldColor.isValid() ? m_fieldColor : pal.color(QPalette::Base));
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);

    const QFontMetrics fm(font());
    const int capHeight = UiFont::px(kCapHeight);
    const int capY = (height() - capHeight) / 2;
    const QColor textColor = pal.color(QPalette::WindowText);
    const QColor hintColor = pal.color(QPalette::PlaceholderText);

    const CaptionLayout shown = captionLayout();
    const QStringList& caps = shown.captions;

    int x = kMargin;
    const int textFlags = Qt::AlignVCenter | Qt::AlignLeft;
    if (caps.isEmpty()) {
        p.setPen(hintColor);
        const QString hint = m_recording ? tr("Press the new shortcut…") : tr("Click to set a shortcut");
        p.drawText(QRect(x, 0, width() - x - kMargin, height()), textFlags, hint);
    } else {
        for (int i = 0; i < caps.size(); ++i) {
            const int w = qMax(capHeight, fm.horizontalAdvance(caps[i]) + shown.padding * 2);
            const QRectF cap(x + 0.5, capY + 0.5, w - 1, capHeight - 1);
            p.setPen(QPen(pal.color(QPalette::Mid), 1));
            p.setBrush(pal.color(QPalette::Midlight));
            p.drawRoundedRect(cap, 5, 5);
            p.setPen(textColor);
            p.drawText(cap, Qt::AlignCenter, caps[i]);
            x += w;
            if (i + 1 < caps.size() || m_recording) {
                p.setPen(hintColor);
                if (shown.showPlus) p.drawText(QRect(x, 0, shown.spacing, height()), Qt::AlignCenter, QStringLiteral("+"));
                x += shown.spacing;
            }
        }
        // 录制中修饰键后面还差主键，用省略号占位提示
        if (m_recording) {
            p.setPen(hintColor);
            p.drawText(QRect(x, 0, capHeight, height()), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("…"));
        }
    }

    // 右侧：清除按钮；被占用时在它左边补一行红字
    int rightEdge = width() - kMargin;
    if (canClear()) {
        const QRect r = clearRect();
        if (m_hoverClear) {
            p.setPen(Qt::NoPen);
            p.setBrush(pal.color(QPalette::Midlight));
            p.drawEllipse(r);
        }
        p.setPen(QPen(textColor, 1.4, Qt::SolidLine, Qt::RoundCap));
        const QPointF c = r.center() + QPointF(0.5, 0.5);
        p.drawLine(c + QPointF(-3.5, -3.5), c + QPointF(3.5, 3.5));
        p.drawLine(c + QPointF(-3.5, 3.5), c + QPointF(3.5, -3.5));
        rightEdge = r.left() - kGap;
    }
    if (m_conflict && !m_recording) {
        p.setPen(kConflictColor);
        // 实在放不下就用省略号，完整说明在悬停提示里
        const int room = std::max(0, rightEdge - x - kGap);
        p.drawText(QRect(rightEdge - room, 0, room, height()), Qt::AlignVCenter | Qt::AlignRight,
                   fm.elidedText(tr("Already in use"), Qt::ElideRight, room));
    }
}

void ShortcutEdit::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    if (canClear() && clearRect().contains(event->position().toPoint())) {
        m_hoverClear = false;
        commit(ShortcutParts());
    } else if (m_recording) {
        stopRecording(true);
    } else {
        startRecording();
    }
}

void ShortcutEdit::mouseMoveEvent(QMouseEvent* event)
{
    const bool hover = canClear() && clearRect().contains(event->position().toPoint());
    if (hover != m_hoverClear) {
        m_hoverClear = hover;
        setCursor(hover ? Qt::ArrowCursor : Qt::PointingHandCursor);
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void ShortcutEdit::leaveEvent(QEvent* event)
{
    if (m_hoverClear) {
        m_hoverClear = false;
        setCursor(Qt::PointingHandCursor);
        update();
    }
    QWidget::leaveEvent(event);
}

void ShortcutEdit::keyPressEvent(QKeyEvent* event)
{
    if (!m_recording) {
        // 键盘用户用回车/空格进入录制
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) {
            startRecording();
            return;
        }
        QWidget::keyPressEvent(event);
        return;
    }

    const int key = event->key();
    if (key == Qt::Key_Escape) {
        stopRecording(true);
        return;
    }
    if (key == Qt::Key_Backspace || key == Qt::Key_Delete) {
        if (m_clearable) commit(ShortcutParts());
        return;
    }
    if (isModifierKey(key)) {
        // 只按修饰键还不是完整组合，只更新预览
        m_held |= (event->modifiers() & kModifierMask) | flagForKey(key);
        update();
        return;
    }

    QString name = keyNameFromQtKey(key);
#ifdef Q_OS_WIN
    // 非拉丁键盘布局（希腊文、俄文等）或按住 Shift 时 key() 不是字母数字，退回到物理虚拟键码
    if (name.isEmpty()) {
        const quint32 vk = event->nativeVirtualKey();
        if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) name = QString(QChar(vk));
    }
#endif
    if (name.isEmpty()) return;   // 不支持的键直接忽略，继续等下一个键

    // 并上录制中见过的修饰键按下事件，避免主键事件的 modifiers() 漏掉其中某个
    const Qt::KeyboardModifiers mods = (event->modifiers() & kModifierMask) | m_held;
    ShortcutParts parts;
    parts.ctrl = mods.testFlag(Qt::ControlModifier);
    parts.shift = mods.testFlag(Qt::ShiftModifier);
    parts.alt = mods.testFlag(Qt::AltModifier);
    parts.meta = mods.testFlag(Qt::MetaModifier);
    parts.key = name;
    commit(parts);
}

void ShortcutEdit::keyReleaseEvent(QKeyEvent* event)
{
    if (m_recording && isModifierKey(event->key())) {
        m_held &= ~Qt::KeyboardModifiers(flagForKey(event->key()));
        update();
        return;
    }
    QWidget::keyReleaseEvent(event);
}

void ShortcutEdit::focusOutEvent(QFocusEvent* event)
{
    if (m_recording) stopRecording(true);
    update();
    QWidget::focusOutEvent(event);
}

void ShortcutEdit::hideEvent(QHideEvent* event)
{
    // 页面被切走时还停在录制态，全局热键就一直是注销的
    if (m_recording) stopRecording(true);
    QWidget::hideEvent(event);
}

void ShortcutEdit::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::EnabledChange) {
        if (!isEnabled() && m_recording) stopRecording(true);
        update();
    } else if (event->type() == QEvent::LanguageChange) {
        refreshToolTip();
    }
    QWidget::changeEvent(event);
}

bool ShortcutEdit::focusNextPrevChild(bool next)
{
    // 录制中 Tab 不能把焦点带走，否则取消录制后用户以为键位被设成了 Tab
    if (m_recording) return false;
    return QWidget::focusNextPrevChild(next);
}

void ShortcutEdit::startRecording()
{
    if (m_recording) return;
    m_recording = true;
    m_held = Qt::KeyboardModifiers();
    // 录制期间先注销全局热键：否则用户想重设时按下当前组合键，会先触发一次听写
    unregisterHotkey();
    m_conflict = false;
    setFocus(Qt::MouseFocusReason);
    update();
}

void ShortcutEdit::stopRecording(bool restore)
{
    if (!m_recording) return;
    m_recording = false;
    m_held = Qt::KeyboardModifiers();
    if (restore) registerGlobalHotkey(formatShortcut(m_parts));
    update();
}

void ShortcutEdit::commit(const ShortcutParts& parts)
{
    m_parts = parts;
    m_recording = false;
    m_held = Qt::KeyboardModifiers();
    const QString shortcut = formatShortcut(m_parts);
    registerGlobalHotkey(shortcut);
    update();
    emit shortcutChanged(shortcut);
}

void ShortcutEdit::refreshToolTip()
{
    if (m_conflict)
        setToolTip(tr("This shortcut is already used by another program, pick a different one"));
    else
        setToolTip(m_clearable ? tr("Click, then press the new shortcut. Esc cancels, Backspace clears.")
                               : tr("Click, then press the new shortcut. Esc cancels."));
}

void ShortcutEdit::unregisterHotkey()
{
    if (!m_hotkey) return;
    if (m_hotkey->isRegistered()) {
        LOG_DEBUG("Unregister global hotkey");
        m_hotkey->setRegistered(false);
    }
    delete m_hotkey;
    m_hotkey = nullptr;
}

void ShortcutEdit::registerGlobalHotkey(const QString& shortcutStr)
{
    unregisterHotkey();
    m_conflict = false;
    if (!shortcutStr.isEmpty()) {
        m_hotkey = new QHotkey(QKeySequence(shortcutStr), true, this);
        if (m_hotkey->isRegistered()) {
            LOG_DEBUG("Register global hotkey");
            connect(m_hotkey, &QHotkey::activated, this, &ShortcutEdit::hotkeyActivated);
        } else {
            // 以前这里静默跳过，用户只能看到「设了没反应」；现在在控件上标红提示
            LOG_WARN(QString("Global hotkey registration failed: %1").arg(shortcutStr));
            m_conflict = true;
            delete m_hotkey;
            m_hotkey = nullptr;
        }
    }
    refreshToolTip();
    update();
}
