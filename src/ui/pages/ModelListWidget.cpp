#include "ModelListWidget.h"
#include "ui/delegates/ModelInfoDelegate.h"
#include "ui/models/ModelInfoModel.h"
#include "ui/controls/UiFont.h"
#include <QEvent>
#include <QListView>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QVariantAnimation>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <functional>

namespace {
constexpr int kCardRadius = 8;
constexpr int kSlideDurationMs = 150;
constexpr int kHoverDelayMs = 100;

QColor headerColor(const QPalette& pal)
{
    const QColor base = pal.color(QPalette::Base);
    const QColor text = pal.color(QPalette::Text);
    constexpr double k = -0.07;
    return QColor::fromRgbF(base.redF() + (text.redF() - base.redF()) * k,
                            base.greenF() + (text.greenF() - base.greenF()) * k,
                            base.blueF() + (text.blueF() - base.blueF()) * k);
}

QColor borderColor(const QPalette& pal)
{
    // 取文字色的淡色：QSS 主题下 Mid 的深浅不稳定，边框容易过重
    QColor c = pal.color(QPalette::Text);
    c.setAlpha(0);
    return c;
}

class HeaderBar : public QWidget {
public:
    using SortKey = ModelInfoModel::SortKey;

    explicit HeaderBar(QWidget* parent) : QWidget(parent)
    {
        UiFont::fixHeight(this, 34);
        setMouseTracking(true);
    }

    std::function<void(SortKey)> onSortClicked;

    void setSortIndicator(SortKey key, Qt::SortOrder order)
    {
        m_key = key;
        m_order = order;
        update();
    }

protected:
    SortKey keyAt(const QPoint& pos) const
    {
        const auto c = ModelInfoDelegate::columns(rect());
        if (c.accuracy.contains(pos)) return SortKey::Accuracy;
        if (c.speed.contains(pos)) return SortKey::Speed;
        return SortKey::Default;
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        setCursor(keyAt(e->pos()) == SortKey::Default ? Qt::ArrowCursor : Qt::PointingHandCursor);
    }

    void mouseReleaseEvent(QMouseEvent* e) override
    {
        const SortKey key = keyAt(e->pos());
        if (e->button() == Qt::LeftButton && key != SortKey::Default && onSortClicked) onSortClicked(key);
    }

    void drawIndicator(QPainter& p, const QRect& col, const QString& title, const QFontMetrics& fm) const
    {
        constexpr double kW = 8, kH = 5;
        const double x = col.left() + fm.horizontalAdvance(title) + 6;
        const double cy = col.center().y();
        QPolygonF tri;
        if (m_order == Qt::DescendingOrder)
            tri << QPointF(x, cy - kH / 2) << QPointF(x + kW, cy - kH / 2) << QPointF(x + kW / 2, cy + kH / 2);
        else
            tri << QPointF(x, cy + kH / 2) << QPointF(x + kW, cy + kH / 2) << QPointF(x + kW / 2, cy - kH / 2);
        p.setPen(Qt::NoPen);
        p.setBrush(palette().color(QPalette::Text));
        p.drawPolygon(tri);
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QPainterPath bg;
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, 0);
        bg.addRoundedRect(r.adjusted(0, 0, 0, kCardRadius), kCardRadius, kCardRadius);
        p.setClipRect(rect());
        p.fillPath(bg, headerColor(palette()));

        QFont f = font();
        f.setPointSizeF(f.pointSizeF() * 0.82);
        f.setBold(true);
        f.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
        p.setFont(f);
        p.setPen(palette().color(QPalette::PlaceholderText));
        const auto c = ModelInfoDelegate::columns(rect());
        const int flags = Qt::AlignLeft | Qt::AlignVCenter;
        p.drawText(c.radio.united(c.name), flags, ModelListWidget::tr("MODEL"));
        const QString accuracyTitle = ModelListWidget::tr("ACCURACY");
        const QString speedTitle = ModelListWidget::tr("SPEED");
        p.setPen(m_key == SortKey::Accuracy ? palette().color(QPalette::Text) : palette().color(QPalette::PlaceholderText));
        p.drawText(c.accuracy, flags, accuracyTitle);
        p.setPen(m_key == SortKey::Speed ? palette().color(QPalette::Text) : palette().color(QPalette::PlaceholderText));
        p.drawText(c.speed, flags, speedTitle);
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(c.features, flags, ModelListWidget::tr("FEATURES"));
        if (m_key == SortKey::Accuracy) drawIndicator(p, c.accuracy, accuracyTitle, QFontMetrics(f));
        if (m_key == SortKey::Speed) drawIndicator(p, c.speed, speedTitle, QFontMetrics(f));
    }

private:
    SortKey m_key = SortKey::Default;
    Qt::SortOrder m_order = Qt::DescendingOrder;
};
}

ModelListWidget::ModelListWidget(QWidget* parent)
    : QWidget(parent)
{
    setupUi();
}

void ModelListWidget::setupUi()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);

    m_model = new ModelInfoModel(this);
    m_list = new QListView(this);
    m_list->setModel(m_model);
    m_delegate = new ModelInfoDelegate(m_list);
    m_list->setItemDelegate(m_delegate);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_list->setMouseTracking(true);
    m_list->setUniformItemSizes(true);
    m_list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->viewport()->setMouseTracking(true);
    m_list->viewport()->installEventFilter(this);

    m_slideAnim = new QVariantAnimation(this);
    m_slideAnim->setStartValue(0.0);
    m_slideAnim->setEndValue(1.0);
    m_slideAnim->setDuration(kSlideDurationMs);
    m_slideAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_slideAnim, &QVariantAnimation::valueChanged, this, &ModelListWidget::onSlideValueChanged);
    connect(m_slideAnim, &QVariantAnimation::finished, this, [this] {
        // 收回动画结束才真正放掉这一行；滑出动画结束时保持停在最右
        if (m_slideAnim->direction() == QAbstractAnimation::Backward) resetSlide();
    });

    m_hoverTimer = new QTimer(this);
    m_hoverTimer->setSingleShot(true);
    m_hoverTimer->setInterval(kHoverDelayMs);
    connect(m_hoverTimer, &QTimer::timeout, this, &ModelListWidget::beginSlideOut);

    auto* header = new HeaderBar(this);
    header->onSortClicked = [this](ModelInfoModel::SortKey key) { onHeaderSortClicked(key); };
    m_header = header;
    layout->addWidget(m_header);
    layout->addWidget(m_list);

    connect(m_list, &QListView::clicked, this, [this](const QModelIndex& index) {
        emit modelActivated(index.data(Qt::DisplayRole).toString());
    });

    // 行高随字号变：列表按内容固定高度，要重新量
    connect(UiFont::notifier(), &UiFont::Notifier::changed, this, [this]() {
        m_list->doItemsLayout();
        fitHeight();
    });

    retranslateUi();
}

void ModelListWidget::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange) {
        this->retranslateUi();
    }
    QWidget::changeEvent(event);
}

void ModelListWidget::retranslateUi()
{
    m_header->update();
    m_list->viewport()->update();
}

void ModelListWidget::onHeaderSortClicked(ModelInfoModel::SortKey key)
{
    if (key != m_sortKey) {
        m_sortKey = key;
        m_sortOrder = Qt::DescendingOrder;
    } else if (m_sortOrder == Qt::DescendingOrder) {
        m_sortOrder = Qt::AscendingOrder;
    } else {
        m_sortKey = kDefaultSortKey;
        m_sortOrder = Qt::DescendingOrder;
    }
    applySort();
}

// 排序会重置模型，选中项要跟着模型走而不是停在原行号
void ModelListWidget::applySort()
{
    const QString selected = currentModel();
    m_model->setSort(m_sortKey, m_sortOrder);
    setCurrentModel(selected);
    static_cast<HeaderBar*>(m_header)->setSortIndicator(m_sortKey, m_sortOrder);
}

void ModelListWidget::setLanguage(const QString& language)
{
    resetSlide();
    m_model->setLanguage(language);
    const QString recommended = m_model->preferredDisplayName();
    m_sortKey = kDefaultSortKey;
    m_sortOrder = Qt::DescendingOrder;
    m_model->setSort(m_sortKey, m_sortOrder);
    static_cast<HeaderBar*>(m_header)->setSortIndicator(m_sortKey, m_sortOrder);
    fitHeight();
    if (!setCurrentModel(recommended) && m_model->rowCount() > 0) m_list->setCurrentIndex(m_model->index(0));
}

void ModelListWidget::setGpuMode(bool gpuMode)
{
    m_model->setGpuMode(gpuMode);
}

bool ModelListWidget::setCurrentModel(const QString& displayName)
{
    const int row = m_model->rowOfDisplayName(displayName);
    if (row < 0) return false;
    m_list->setCurrentIndex(m_model->index(row));
    return true;
}

QString ModelListWidget::currentModel() const
{
    const QModelIndex index = m_list->currentIndex();
    return index.isValid() ? index.data(Qt::DisplayRole).toString() : QString();
}

void ModelListWidget::refreshInstalled()
{
    // 卸载后这一行不再是"已安装"，按钮要立刻收掉，不等鼠标移开
    resetSlide();
    m_model->refreshInstalled();
}

void ModelListWidget::setDownloadTracker(ModelDownloadTracker* tracker)
{
    m_tracker = tracker;
    m_model->setTracker(tracker);
}

bool ModelListWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != m_list->viewport()) return QWidget::eventFilter(watched, event);

    switch (event->type()) {
    case QEvent::MouseMove:
        onViewportMouseMoved(static_cast<QMouseEvent*>(event)->position().toPoint());
        break;
    case QEvent::Leave:
        onViewportMouseMoved(QPoint(-1, -1));
        break;
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease: {
        if (!m_tracker) break;
        auto* me = static_cast<QMouseEvent*>(event);
        const QModelIndex index = m_list->indexAt(me->position().toPoint());
        if (me->button() != Qt::LeftButton || !index.isValid()) break;
        const auto state = static_cast<ModelDownloadTracker::State>(index.data(ModelInfoModel::DownloadStateRole).toInt());
        // 按钮没滑到头之前不算按钮：此时那一格还露着标签，点下去只是选中这一行
        const bool uninstallable = index.data(ModelInfoModel::InstalledRole).toBool() && isSlideFullyOut(index);
        const auto action = ModelInfoDelegate::actionAt(m_list->visualRect(index), me->position().toPoint(), state, uninstallable);
        if (action == ModelInfoDelegate::Action::None) break;
        // 按下和松开都拦住：不然会顺带把这一行选成当前模型
        if (event->type() == QEvent::MouseButtonRelease) {
            if (action == ModelInfoDelegate::Action::Uninstall) {
                emit uninstallRequested(index.data(ModelInfoModel::RepoIdRole).toString());
            } else {
                // GPU 版在下载时，取消/重试针对的是 GPU 版自己的仓库
                const QString repoId = index.data(ModelInfoModel::DownloadRepoIdRole).toString();
                if (action == ModelInfoDelegate::Action::Cancel) emit cancelRequested(repoId);
                else emit retryRequested(repoId);
            }
        }
        return true;
    }
    default:
        break;
    }
    return QWidget::eventFilter(watched, event);
}

void ModelListWidget::onViewportMouseMoved(const QPoint& pos)
{
    QModelIndex target = m_list->indexAt(pos);
    if (target.isValid()) {
        const auto state = static_cast<ModelDownloadTracker::State>(target.data(ModelInfoModel::DownloadStateRole).toInt());
        if (state != ModelDownloadTracker::State::None || !target.data(ModelInfoModel::InstalledRole).toBool())
            target = QModelIndex();
    }

    if (QModelIndex(m_hoverRow) != target) {
        m_hoverTimer->stop();
        if (!target.isValid()) {
            m_hoverRow = QPersistentModelIndex();
            beginSlideBack();
        } else if (QModelIndex(m_slideRow) == target) {
            m_hoverRow = target;
            if (m_slideAnim->direction() == QAbstractAnimation::Backward) beginSlideOut();
        } else {
            resetSlide();
            m_hoverRow = target;
            m_hoverTimer->start();
        }
    }

    bool hot = false;
    if (m_slideRow.isValid() && isSlideFullyOut(m_slideRow)) {
        hot = ModelInfoDelegate::actionRect(m_list->visualRect(m_slideRow)).contains(pos);
    }
    if (hot != m_buttonHot) {
        m_buttonHot = hot;
        m_list->viewport()->setCursor(hot ? Qt::PointingHandCursor : Qt::ArrowCursor);
        applySlideToDelegate(m_slideAnim->currentValue().toReal());
    }
}

void ModelListWidget::beginSlideOut()
{
    if (!m_hoverRow.isValid()) return;
    m_slideRow = m_hoverRow;
    m_slideAnim->setDirection(QAbstractAnimation::Forward);
    if (m_slideAnim->state() != QAbstractAnimation::Running) m_slideAnim->start();
}

void ModelListWidget::beginSlideBack()
{
    if (!m_slideRow.isValid()) return;
    m_slideAnim->setDirection(QAbstractAnimation::Backward);
    if (m_slideAnim->state() != QAbstractAnimation::Running) m_slideAnim->start();
}

void ModelListWidget::resetSlide()
{
    m_hoverTimer->stop();
    m_slideAnim->stop();
    m_slideAnim->setDirection(QAbstractAnimation::Forward);
    const QModelIndex old = m_slideRow;
    m_slideRow = QPersistentModelIndex();
    m_hoverRow = QPersistentModelIndex();
    if (m_buttonHot) {
        m_buttonHot = false;
        m_list->viewport()->setCursor(Qt::ArrowCursor);
    }
    m_delegate->setSlide(QPersistentModelIndex(), 0.0, false);
    if (old.isValid()) m_list->update(old);
}

bool ModelListWidget::isSlideFullyOut(const QModelIndex& index) const
{
    return QModelIndex(m_slideRow) == index && m_slideAnim->currentValue().toReal() >= 1.0;
}

void ModelListWidget::onSlideValueChanged(const QVariant& value)
{
    applySlideToDelegate(value.toReal());
}

void ModelListWidget::applySlideToDelegate(qreal progress)
{
    if (!m_slideRow.isValid()) return;
    m_delegate->setSlide(m_slideRow, progress, m_buttonHot);
    m_list->update(QModelIndex(m_slideRow));
}

void ModelListWidget::fitHeight()
{
    const int rowH = m_model->rowCount() > 0 ? m_list->sizeHintForRow(0) : 0;
    m_list->setFixedHeight(rowH * m_model->rowCount() + 2 * m_list->frameWidth());
}

void ModelListWidget::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(borderColor(palette()));
    p.setBrush(headerColor(palette()));
    p.drawRoundedRect(card, kCardRadius, kCardRadius);
}

void ModelListWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    QPainterPath path;
    const QRect r = m_list->rect();
    path.addRoundedRect(QRectF(r).adjusted(0, -kCardRadius, 0, 0), kCardRadius - 1, kCardRadius - 1);
    m_list->setMask(QRegion(path.toFillPolygon().toPolygon()));
}
