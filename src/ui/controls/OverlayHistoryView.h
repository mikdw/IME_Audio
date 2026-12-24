#pragma once
#include "TranscriptListView.h"

class TranscriptLineDelegate;
class TranscriptLineModel;

// @brief 放大后的悬浮窗里的完整历史：只读、不抢焦点；滚动规则见 TranscriptListView
class OverlayHistoryView : public TranscriptListView
{
public:
    explicit OverlayHistoryView(QWidget* parent);

    void setHistory(TranscriptLineModel* model);
    // 颜色跟悬浮窗主题、字号跟字幕字号，都不跟主窗口的 QSS
    void setAppearance(const QFont& font, const QColor& text, const QColor& muted, const QColor& handle);

protected:
    // 点在行上什么都不做：不选中、不改当前行（改当前行会把半露出来的那一行滚进视野）
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    TranscriptLineDelegate* m_delegate = nullptr;
    QMetaObject::Connection m_resetConnection;
};
