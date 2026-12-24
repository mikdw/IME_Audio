#pragma once
#include <QListView>
#include <QPersistentModelIndex>

class TranscriptLineDelegate;
class TranscriptLineModel;

// @brief 放大后的悬浮窗里的完整历史：只读、不抢焦点。本来在底部才跟随新句子；
// 往上翻看时，新句子、补上来的译文、改尺寸都不挪动眼前那一行
class OverlayHistoryView : public QListView
{
public:
    explicit OverlayHistoryView(QWidget* parent);

    void setHistory(TranscriptLineModel* model);
    // 颜色跟悬浮窗主题、字号跟字幕字号，都不跟主窗口的 QSS
    void setAppearance(const QFont& font, const QColor& text, const QColor& muted, const QColor& handle);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    // 点在行上什么都不做：不选中、不改当前行（改当前行会把半露出来的那一行滚进视野）
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    bool atEnd() const;
    void remember();
    void restorePosition();
    void relayout();

    TranscriptLineDelegate* m_delegate = nullptr;
    TranscriptLineModel* m_history = nullptr;
    bool m_follow = true;
    QPersistentModelIndex m_anchor;   // 视口顶上那一行，和它顶边相对视口的偏移
    int m_anchorTop = 0;
    bool m_restoring = false;         // 重排过程中的滚动不是用户翻的，不记
};
