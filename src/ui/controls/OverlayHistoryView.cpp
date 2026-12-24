#include "OverlayHistoryView.h"
#include "UiFont.h"
#include "ui/delegates/TranscriptLineDelegate.h"
#include "ui/models/TranscriptLineModel.h"
#include <QMouseEvent>
#include <QScrollBar>

namespace {
QString css(const QColor& c)
{
    return QStringLiteral("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());
}
}

OverlayHistoryView::OverlayHistoryView(QWidget* parent)
    : TranscriptListView(parent)
{
    setObjectName(QStringLiteral("overlay_history_list"));
    // 听写结果是打进前台窗口的，悬浮窗里任何一个部件都不能拿焦点
    setFocusPolicy(Qt::NoFocus);
    viewport()->setFocusPolicy(Qt::NoFocus);
    verticalScrollBar()->setFocusPolicy(Qt::NoFocus);
    verticalScrollBar()->setContextMenuPolicy(Qt::NoContextMenu);   // Qt 自带的滚动菜单会弹出来
    setFrameShape(QFrame::NoFrame);
    setSelectionMode(QAbstractItemView::NoSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setAutoScroll(false);
    // 鼠标在悬浮窗边缘上是改尺寸的光标，不能带进列表里
    setCursor(Qt::ArrowCursor);
    verticalScrollBar()->setCursor(Qt::ArrowCursor);

    m_delegate = new TranscriptLineDelegate(this);
    m_delegate->setStacked(true);
    setItemDelegate(m_delegate);
}

void OverlayHistoryView::setHistory(TranscriptLineModel* history)
{
    if (history == model()) return;
    m_delegate->clearCache();
    setModel(history);
    disconnect(m_resetConnection);
    if (history) m_resetConnection = connect(history, &QAbstractItemModel::modelReset, this, [this]() { m_delegate->clearCache(); });
}

void OverlayHistoryView::setAppearance(const QFont& font, const QColor& text, const QColor& muted, const QColor& handle)
{
    QPalette palette = this->palette();
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::PlaceholderText, muted);
    m_delegate->setCompact(palette);

    QColor hover = handle;
    hover.setAlpha(std::min(255, handle.alpha() * 2));
    const int bar = UiFont::px(10);
    // 全局 QSS 给所有控件铺底色、定字体，这里要盖掉
    setStyleSheet(QStringLiteral(
        "QListView { background: transparent; border: none; font-family: \"%1\"; font-size: %2pt; }"
        "QListView > QWidget { background: transparent; }"   // 视口和滚动条的容器
        "QScrollBar:vertical { background: transparent; width: %3px; margin: 0; border: none; }"
        "QScrollBar::handle:vertical { background: %4; min-height: %5px; border-radius: %6px; margin: 1px 2px; }"
        "QScrollBar::handle:vertical:hover { background: %7; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }")
        .arg(font.family()).arg(font.pointSizeF()).arg(bar).arg(css(handle)).arg(UiFont::px(32))
        .arg((bar - 4) / 2).arg(css(hover)));
    ensurePolished();
    relayout();
}

void OverlayHistoryView::mousePressEvent(QMouseEvent* event) { event->accept(); }
void OverlayHistoryView::mouseMoveEvent(QMouseEvent* event) { event->accept(); }
void OverlayHistoryView::mouseReleaseEvent(QMouseEvent* event) { event->accept(); }
void OverlayHistoryView::mouseDoubleClickEvent(QMouseEvent* event) { event->accept(); }
