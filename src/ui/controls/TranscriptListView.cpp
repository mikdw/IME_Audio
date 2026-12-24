#include "TranscriptListView.h"
#include <QScopedValueRollback>
#include <QScrollBar>

namespace {
constexpr int kBottomSlack = 4;   // 差这几个像素也算在末尾
}

TranscriptListView::TranscriptListView(QWidget* parent)
    : QListView(parent)
{
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setResizeMode(QListView::Adjust);   // 行高随宽度换行变化，窗口缩放时要重新排版
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        if (m_restoring) return;
        remember();
        emit scrolledByUser();
    });
    // Qt 自己安排的重排（换字体、换主题、切换左右 / 上下排列）也会改变内容高度
    connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, [this]() {
        if (m_restoring) return;
        QScopedValueRollback<bool> guard(m_restoring, true);
        restorePosition();
    });
}

void TranscriptListView::setModel(QAbstractItemModel* model)
{
    for (const QMetaObject::Connection& c : m_modelConnections) disconnect(c);
    m_modelConnections.clear();
    QScopedValueRollback<bool> guard(m_restoring, true);
    m_follow = true;
    m_anchor = QPersistentModelIndex();
    QListView::setModel(model);
    if (!model) return;
    // 在 QListView::setModel 之后连：视图自己先处理完这次变化，这里再排版、归位
    m_modelConnections = {
        connect(model, &QAbstractItemModel::rowsInserted, this, &TranscriptListView::relayout),
        connect(model, &QAbstractItemModel::rowsRemoved, this, &TranscriptListView::relayout),
        // 补上译文行高会变，QListView 收到 dataChanged 不会自己重排
        connect(model, &QAbstractItemModel::dataChanged, this, &TranscriptListView::relayout),
        connect(model, &QAbstractItemModel::modelReset, this, [this]() {
            m_follow = true;
            relayout();
        }),
    };
    relayout();
}

bool TranscriptListView::atEnd() const
{
    const QScrollBar* bar = verticalScrollBar();
    return bar->value() >= bar->maximum() - kBottomSlack;
}

void TranscriptListView::remember()
{
    m_follow = atEnd();
    rememberAnchor();
}

void TranscriptListView::rememberAnchor()
{
    const QModelIndex top = indexAt(QPoint(viewport()->width() / 2, 0));
    m_anchor = top;
    m_anchorTop = top.isValid() ? visualRect(top).top() : 0;
}

void TranscriptListView::restorePosition()
{
    QScrollBar* bar = verticalScrollBar();
    if (m_follow && !m_held) {
        bar->setValue(bar->maximum());
        return;
    }
    if (m_anchor.isValid()) {
        const QRect r = visualRect(m_anchor);
        // 字号改小后这一行可能比原来露在外面的部分还矮，至少留它在视口里
        bar->setValue(bar->value() + r.top() - std::max(m_anchorTop, 1 - r.height()));
    }
}

// 放大、行变矮也能把人带到末尾，之后照样跟随。要在内容变化之后、重排之前调用，这时滚动条反映的还是变化之前
void TranscriptListView::noticeEnd()
{
    m_follow = m_follow || atEnd();
}

void TranscriptListView::followEnd()
{
    m_follow = true;
    m_held = false;
    relayout();
}

void TranscriptListView::setHeld(bool held)
{
    if (held == m_held) return;
    m_held = held;
    if (!held) return;
    noticeEnd();
    rememberAnchor();   // 跟随时顶上那一行一直在换，从现在起要盯住它
}

void TranscriptListView::reveal(const QModelIndex& index)
{
    QScopedValueRollback<bool> guard(m_restoring, true);
    scrollTo(index);
    rememberAnchor();
}

void TranscriptListView::relayout()
{
    if (!isVisible()) return;   // 看不见时不排版，showEvent 里一次做完
    if (!m_held) noticeEnd();
    QScopedValueRollback<bool> guard(m_restoring, true);
    doItemsLayout();
    restorePosition();
}

void TranscriptListView::resizeEvent(QResizeEvent* event)
{
    QScopedValueRollback<bool> guard(m_restoring, true);
    QListView::resizeEvent(event);
    if (!isVisible()) return;
    doItemsLayout();
    restorePosition();
}

void TranscriptListView::showEvent(QShowEvent* event)
{
    {
        QScopedValueRollback<bool> guard(m_restoring, true);
        QListView::showEvent(event);
    }
    relayout();
}
