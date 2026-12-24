#include "inforbarmanager.h"
#include <QPointer>

QMap<InforBarPosition, InforBarManager*> InforBarManager::managers;

InforBarManager::InforBarManager()
    : m_spacing(16), m_margin(24)
{
}

QPoint InforBarManager::pos(InforBar* inforBar, const QSize& parentSize) const
{
    Q_UNUSED(inforBar)
    Q_UNUSED(parentSize)
    return QPoint();
}

QPoint InforBarManager::slideStartPos(InforBar* inforBar) const
{
    Q_UNUSED(inforBar)
    return QPoint();
}

void InforBarManager::add(InforBar* inforBar)
{
    QWidget* parent = inforBar->parentWidget();
    // 父窗口重新显示时 showEvent 会再进来一次
    if (m_inforBars.value(parent).contains(inforBar)) return;
    m_inforBars[parent].append(inforBar);
    if (parent) parent->installEventFilter(this);

    connect(inforBar, &InforBar::closeSignal, this, [this, inforBar]() { remove(inforBar); });
    // 没走 close 就被销毁（跟着父窗口一起析构）时也要摘掉，免得留下悬空指针
    connect(inforBar, &QObject::destroyed, this, [this, inforBar]() { remove(inforBar); });

    closeOverflow(parent);
    moveBar(inforBar, slideStartPos(inforBar), pos(inforBar));
}

// 此时 inforBar 可能正在析构，只能拿它的地址做比较
void InforBarManager::remove(InforBar* inforBar)
{
    for (auto it = m_inforBars.begin(); it != m_inforBars.end(); ++it) {
        if (!it.value().removeOne(inforBar)) continue;
        QWidget* parent = it.key();
        if (it.value().isEmpty()) {
            m_inforBars.erase(it);
        } else if (parent) {
            // 父窗口可能正在析构子控件，等它做完再挪剩下的
            QPointer<QWidget> alive(parent);
            QMetaObject::invokeMethod(this, [this, alive]() {
                if (alive) reflow(alive);
            }, Qt::QueuedConnection);
        }
        return;
    }
}

// 叠得太高放不下时先收掉最早的，最新的一条必须整条看得见
void InforBarManager::closeOverflow(QWidget* parent)
{
    if (!parent) return;
    const auto fits = [&]() {
        InforBar* newest = m_inforBars[parent].last();
        const int top = pos(newest).y();
        return top >= 0 && top + newest->height() <= parent->height();
    };
    for (qsizetype extra = m_inforBars.value(parent).size() - 1; extra > 0 && !fits(); --extra)
        m_inforBars[parent].first()->close();
}

void InforBarManager::reflow(QWidget* parent)
{
    const QList<InforBar*> bars = m_inforBars.value(parent);
    for (InforBar* bar : bars) moveBar(bar, bar->pos(), pos(bar));
}

void InforBarManager::moveBar(InforBar* inforBar, const QPoint& from, const QPoint& to)
{
    auto* animation = inforBar->findChild<QPropertyAnimation*>(QStringLiteral("move_animation"));
    if (!animation) {
        animation = new QPropertyAnimation(inforBar, "pos", inforBar);
        animation->setObjectName(QStringLiteral("move_animation"));
        animation->setDuration(400);
        animation->setEasingCurve(QEasingCurve::OutCubic);
    }
    animation->stop();
    inforBar->move(from);
    animation->setStartValue(from);
    animation->setEndValue(to);
    animation->start();
}


InforBarManager* InforBarManager::make(InforBarPosition position)
{
    if (!managers.contains(position)) {
        qWarning("Invalid InfoBarPosition: %d", static_cast<int>(position));
        return nullptr;
    }
    return managers[position];
}


bool InforBarManager::eventFilter(QObject* obj, QEvent* e)
{
    if (e->type() == QEvent::Resize || e->type() == QEvent::WindowStateChange) {
        auto* parent = static_cast<QWidget*>(obj);
        // 先全部重排定好高度，位置取决于前面各条的高度
        const QList<InforBar*> before = m_inforBars.value(parent);
        for (InforBar* bar : before) bar->relayout();
        if (parent->isVisible()) closeOverflow(parent);
        const QList<InforBar*> bars = m_inforBars.value(parent);
        for (InforBar* bar : bars) {
            const QPoint target = pos(bar);
            moveBar(bar, target, target);
        }
    }
    return QObject::eventFilter(obj, e);
}
