#pragma once

#include <QWidget>
#include <QColor>
#include <QRect>
#include <QString>
#include <QStringList>
#include "ui/format/ShortcutFormat.h"

class QHotkey;

class StatusIndicator : public QWidget {
    Q_OBJECT
public:
    explicit StatusIndicator(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedSize(16, 16);
    }

    void setListening(bool listening) {
        m_color = listening ? QColor("#22c55e") : QColor("#ef4444");
        m_listening = listening;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QColor m_color = QColor("#ef4444");
    bool m_listening = false;
};

// @brief 全局快捷键输入框：点一下进入录制，直接按组合键即可，组合键显示成键帽。
// 对外接口沿用旧版（getShortCut/setShortCut、三个信号），存储格式不变（如 "Ctrl+Alt+Y"）。
class ShortcutEdit : public QWidget {
    Q_OBJECT
    // 输入框底色：由主题 QSS 设置（qproperty-fieldColor），和 QLineEdit/QSpinBox 同色；不设置时退回 palette Base
    Q_PROPERTY(QColor fieldColor READ fieldColor WRITE setFieldColor)
public:
    explicit ShortcutEdit(QWidget* parent = nullptr);
    ~ShortcutEdit() override;

    QString getShortCut() const;
    void setShortCut(const QString& shortcut);

    // 当前是否在等用户按键；录制期间全局热键已临时注销
    bool isRecording() const { return m_recording; }
    // 组合键被别的程序占用，注册失败
    bool hasConflict() const { return m_conflict; }
    QColor fieldColor() const { return m_fieldColor; }
    void setFieldColor(const QColor& c) { m_fieldColor = c; update(); }
    void setClearable(bool on);
    // 键帽上的字和键帽之间的间隔；放不下时逐级收紧，最后的按键不能被截掉
    struct CaptionLayout {
        QStringList captions;
        int spacing = 0;
        bool showPlus = true;
        int padding = 0;   // 键帽里文字两侧的留白
    };
    CaptionLayout captionLayout() const;
    int captionsWidth(const CaptionLayout& layout) const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void hotkeyActivated();
    void shortcutChanged(const QString& shortcut);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void changeEvent(QEvent* event) override;
    bool focusNextPrevChild(bool next) override;

private:
    void startRecording();
    void stopRecording(bool restore);
    void commit(const ShortcutParts& parts);
    void refreshToolTip();
    void registerGlobalHotkey(const QString& shortcutStr);
    void unregisterHotkey();

    QStringList captionsFor(const ShortcutParts& parts) const;
    ShortcutParts shownParts() const;
    QRect clearRect() const;
    bool canClear() const { return m_clearable && !m_recording && !formatShortcut(m_parts).isEmpty(); }

    ShortcutParts m_parts;
    QHotkey* m_hotkey = nullptr;
    bool m_recording = false;
    bool m_conflict = false;
    QColor m_fieldColor;
    bool m_clearable = true;
    bool m_hoverClear = false;
    Qt::KeyboardModifiers m_held;   // 录制中当前按住的修饰键，用来实时预览
};
