#include "OverlayHistoryView.h"
#include "UiFont.h"
#include "ui/delegates/TranscriptLineDelegate.h"
#include "ui/models/TranscriptLineModel.h"
#include <QMouseEvent>
#include <QScopedValueRollback>
#include <QScrollBar>

namespace {
constexpr int kBottomSlack = 4;   // 和实时转录页一样：差这几个像素也算在底部

QString css(const QColor& c)
{
    return QStringLiteral("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());
}
}

OverlayHistoryView::OverlayHistoryView(QWidget* parent)
    : QListView(parent)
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
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setResizeMode(QListView::Adjust);
    // 鼠标在悬浮窗边缘上是改尺寸的光标，不能带进列表里
    setCursor(Qt::ArrowCursor);
    verticalScrollBar()->setCursor(Qt::ArrowCursor);

    m_delegate = new TranscriptLineDelegate(this);
    m_delegate->setStacked(true);
    setItemDelegate(m_delegate);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        if (!m_restoring) remember();
    });
}

void OverlayHistoryView::setHistory(TranscriptLineModel* model)
{
    if (model == m_history) return;
    if (m_history) disconnect(m_history, nullptr, this, nullptr);
    QScopedValueRollback<bool> guard(m_restoring, true);
    m_history = model;
    m_follow = true;
    m_anchor = QPersistentModelIndex();
    setModel(model);
    m_delegate->clearCache();
    if (!model) return;
    // 在 setModel 之后连：视图自己先处理完这次变化，这里再排版、归位
    connect(model, &QAbstractItemModel::rowsInserted, this, [this]() { relayout(); });
    connect(model, &QAbstractItemModel::rowsRemoved, this, [this]() { relayout(); });
    // 补上译文行高会变，QListView 收到 dataChanged 不会自己重排
    connect(model, &QAbstractItemModel::dataChanged, this, [this]() { relayout(); });
    connect(model, &QAbstractItemModel::modelReset, this, [this]() {
        m_follow = true;
        m_delegate->clearCache();
        relayout();
    });
    connect(model, &QObject::destroyed, this, [this]() { m_history = nullptr; });
    relayout();
}

void OverlayHistoryView::setAppearance(const QFont& font, const QColor& text, const QColor& muted, const QColor& handle)
{
    // 换字号时 Qt 自己会重排、夹滚动值，那些不是用户翻的
    QScopedValueRollback<bool> guard(m_restoring, true);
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

bool OverlayHistoryView::atEnd() const
{
    const QScrollBar* bar = verticalScrollBar();
    return bar->value() >= bar->maximum() - kBottomSlack;
}

void OverlayHistoryView::remember()
{
    m_follow = atEnd();
    const QModelIndex top = indexAt(QPoint(viewport()->width() / 2, 0));
    m_anchor = top;
    m_anchorTop = top.isValid() ? visualRect(top).top() : 0;
}

void OverlayHistoryView::restorePosition()
{
    QScrollBar* bar = verticalScrollBar();
    if (m_follow) {
        bar->setValue(bar->maximum());
        return;
    }
    if (m_anchor.isValid()) {
        const QRect r = visualRect(m_anchor);
        // 字号改小后这一行可能比原来露在外面的部分还矮，至少留它在视口里
        bar->setValue(bar->value() + r.top() - std::max(m_anchorTop, 1 - r.height()));
    }
    // 放大、行变矮也能把人带到底部，之后照样跟随
    m_follow = atEnd();
}

void OverlayHistoryView::relayout()
{
    if (!isVisible()) return;   // 看不见时不排版，showEvent 里一次做完
    QScopedValueRollback<bool> guard(m_restoring, true);
    doItemsLayout();
    restorePosition();
}

void OverlayHistoryView::resizeEvent(QResizeEvent* event)
{
    QScopedValueRollback<bool> guard(m_restoring, true);
    QListView::resizeEvent(event);
    if (!isVisible()) return;
    doItemsLayout();
    restorePosition();
}

void OverlayHistoryView::showEvent(QShowEvent* event)
{
    {
        QScopedValueRollback<bool> guard(m_restoring, true);
        QListView::showEvent(event);
    }
    relayout();
}

void OverlayHistoryView::mousePressEvent(QMouseEvent* event) { event->accept(); }
void OverlayHistoryView::mouseMoveEvent(QMouseEvent* event) { event->accept(); }
void OverlayHistoryView::mouseReleaseEvent(QMouseEvent* event) { event->accept(); }
void OverlayHistoryView::mouseDoubleClickEvent(QMouseEvent* event) { event->accept(); }
