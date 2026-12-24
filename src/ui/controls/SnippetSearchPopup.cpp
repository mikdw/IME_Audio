#include "SnippetSearchPopup.h"

#include <QApplication>
#include <QCursor>
#include <QDrag>
#include <QEvent>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMimeData>
#include <QMouseEvent>
#include <QImageReader>
#include <QPixmap>
#include <QScreen>
#include <QStandardItemModel>
#include <QVBoxLayout>
#include <algorithm>

#include "services/PrefixWatcher.h"
#include "services/SnippetPaster.h"
#include "snippets/SnippetStore.h"
#include "ui/controls/UiFont.h"

namespace {

constexpr int kShadowMargin = 24;   
constexpr int kKeywordRole = Qt::UserRole + 7;
constexpr int kDepthRole = Qt::UserRole + 8;
constexpr int kHeaderRole = Qt::UserRole + 9;
constexpr int kIndentPx = 14;

class ResultDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override {
        return QSize(0, UiFont::px(index.data(kHeaderRole).toBool() ? 24 : 32));
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const int indent = index.data(kDepthRole).toInt() * kIndentPx;

        if (index.data(kHeaderRole).toBool()) {
            QFont bold = option.font;
            bold.setBold(true);
            bold.setPointSizeF(qMax(7.0, option.font.pointSizeF() - 1));
            painter->setFont(bold);
            QColor muted = option.palette.color(QPalette::Text);
            muted.setAlpha(150);
            painter->setPen(muted);
            const QRect r = option.rect.adjusted(12 + indent, 0, -12, 0);
            painter->drawText(r, Qt::AlignVCenter | Qt::AlignLeft,
                              painter->fontMetrics().elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, r.width()));
            painter->restore();
            return;
        }

        const QRect row = option.rect.adjusted(2 + indent, 2, -2, -2);
        const bool selectable = index.flags() & Qt::ItemIsSelectable;
        const bool selected = selectable && (option.state & QStyle::State_Selected);

        if (selected) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(option.palette.color(QPalette::Highlight));
            painter->drawRoundedRect(row, 8, 8);
        }
        const QColor text = option.palette.color(selected ? QPalette::HighlightedText : QPalette::Text);
        QColor muted = text;
        muted.setAlpha(selected ? 200 : 140);

        QRect inner = row.adjusted(12, 0, -12, 0);
        const QString keyword = index.data(kKeywordRole).toString();
        if (!keyword.isEmpty()) {
            QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
            mono.setPointSizeF(option.font.pointSizeF() - 1);
            painter->setFont(mono);
            painter->setPen(muted);
            const int w = painter->fontMetrics().horizontalAdvance(keyword);
            painter->drawText(QRect(inner.right() - w, inner.top(), w, inner.height()),
                              Qt::AlignVCenter | Qt::AlignRight, keyword);
            inner.setRight(inner.right() - w - 12);
        }
        painter->setFont(option.font);
        painter->setPen(selectable ? text : muted);
        painter->drawText(inner, Qt::AlignVCenter | Qt::AlignLeft,
                          painter->fontMetrics().elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight,
                                                            inner.width()));
        painter->restore();
    }
};

constexpr int kPreviewImageW = 190;
constexpr int kPreviewImageH = 110;
constexpr int kPopupW = 560;
constexpr int kPopupH = 320;
constexpr int kOutsideClickPollMs = 40;
constexpr int kMaxResults = 200;
constexpr int kPasteDelayMs = 150;
constexpr int kIdleHideMs = 15000;
constexpr int kBlurHideDelayMs = 150;

}

SnippetSearchPopup::SnippetSearchPopup(SnippetStore* store, SnippetPaster* paster, QWidget *parent)
    // NoDropShadowWindowHint：卡片自己画了阴影，mac 上系统还会按半透明窗口的轮廓再加一层，叠出重影
    : QWidget(parent, Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool
                          | Qt::NoDropShadowWindowHint),
      m_store(store), m_paster(paster) {
    // 打字前缀呼出时本应用不是前台，mac 上 Tool 窗口会在应用失活时被系统隐藏，必须声明始终显示
    setAttribute(Qt::WA_MacAlwaysShowToolWindow);
    setupUi();
    retranslateUi();

    // 打字前缀模式下弹窗拿不到焦点、也收不到失焦事件；用户转去做别的事时靠闲置超时收起
    m_idleTimer.setSingleShot(true);
    m_idleTimer.setInterval(kIdleHideMs);
    connect(&m_idleTimer, &QTimer::timeout, this, [this]() {
        if (isVisible() && m_queryMode && !underMouse() && !m_dragging) hidePopup();
    });
    // 打字前缀模式下收不到失焦，也收不到弹窗外的点击；轮询全局鼠标，点到卡片外面就收起，和热键呼出的表现一致
    m_outsideClickTimer.setInterval(kOutsideClickPollMs);
    connect(&m_outsideClickTimer, &QTimer::timeout, this, [this]() {
        const bool down = ForegroundWindow::isMouseButtonDown();
        const bool pressed = down && !m_mouseWasDown;
        m_mouseWasDown = down;
        if (!pressed || !isVisible() || !m_queryMode || m_dragging) return;
        const QRect card = geometry().adjusted(kShadowMargin, kShadowMargin, -kShadowMargin, -kShadowMargin);
        if (!card.contains(QCursor::pos())) hidePopup();
    });
    m_hideTimer.setSingleShot(true);
    connect(&m_hideTimer, &QTimer::timeout, this, [this]() {
        if (isVisible() && !isActiveWindow() && !m_dragging && !m_queryMode) hidePopup();   // 拖动时焦点在系统的拖放循环里
    });
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this]() { refreshList(); });
    connect(m_listView, &QListView::clicked, this, [this](const QModelIndex& index) {
        if (!m_dragged) triggerPaste(index);
    });
    connect(m_listView, &QListView::entered, this, [this](const QModelIndex& index) {
        if (index.flags() & Qt::ItemIsSelectable) m_listView->setCurrentIndex(index);
    });
    connect(m_listView->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex& current, const QModelIndex&) { updatePreview(current); });

    m_searchEdit->installEventFilter(this);
    m_listView->installEventFilter(this);
    m_listView->viewport()->installEventFilter(this);
}

void SnippetSearchPopup::setupUi() {
    setAttribute(Qt::WA_TranslucentBackground);
    const auto fitToFont = [this]() {
        resize(UiFont::px(kPopupW) + 2 * kShadowMargin, UiFont::px(kPopupH) + 2 * kShadowMargin);
    };
    fitToFont();
    connect(UiFont::notifier(), &UiFont::Notifier::changed, this, fitToFont);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(kShadowMargin, kShadowMargin, kShadowMargin, kShadowMargin);

    auto* card = new QFrame(this);
    card->setObjectName("snippetCard");
    card->setStyleSheet("#snippetCard { background: palette(window); border: 1px solid palette(midlight);"
                        " border-radius: 12px; }");
    auto* shadow = new QGraphicsDropShadowEffect(card);
    shadow->setBlurRadius(kShadowMargin * 2);
    shadow->setOffset(0, 10);
    shadow->setColor(QColor(0, 0, 0, 95));
    card->setGraphicsEffect(shadow);
    outer->addWidget(card);

    auto* mainLayout = new QVBoxLayout(card);
    mainLayout->setContentsMargins(14, 12, 14, 10);
    mainLayout->setSpacing(8);

    m_searchEdit = new QLineEdit(card);
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setStyleSheet("QLineEdit { border: none; background: transparent; padding: 6px 4px; }");
    QFont searchFont = m_searchEdit->font();
    searchFont.setPointSizeF(searchFont.pointSizeF() + 2);
    m_searchEdit->setFont(searchFont);
    mainLayout->addWidget(m_searchEdit);

    auto* divider = new QFrame(card);
    divider->setFixedHeight(1);
    divider->setStyleSheet("background: palette(midlight);");
    mainLayout->addWidget(divider);

    auto* midLayout = new QHBoxLayout();
    midLayout->setSpacing(12);

    m_model = new QStandardItemModel(this);
    m_listView = new QListView(card);
    m_listView->setModel(m_model);
    m_listView->setItemDelegate(new ResultDelegate(m_listView));
    m_listView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_listView->setFrameShape(QFrame::NoFrame);
    m_listView->setStyleSheet("QListView { background: palette(base); outline: none; border: 1px solid palette(midlight); border-radius: 10px; }");
    m_listView->setUniformItemSizes(false);  
    m_listView->setMouseTracking(true);
    m_listView->viewport()->setMouseTracking(true);
    midLayout->addWidget(m_listView, 5);

    auto* preview = new QFrame(card);
    preview->setObjectName("snippetPreview");
    preview->setStyleSheet("#snippetPreview { background: palette(base); border-radius: 10px; }");
    auto* previewLayout = new QVBoxLayout(preview);
    previewLayout->setContentsMargins(14, 12, 14, 12);
    previewLayout->setSpacing(8);

    m_previewPath = new QLabel(preview);
    m_previewPath->setWordWrap(true);
    m_previewPath->setEnabled(false);
    m_previewTitle = new QLabel(preview);
    m_previewTitle->setWordWrap(true);
    QFont bold = m_previewTitle->font();
    bold.setBold(true);
    bold.setPointSizeF(bold.pointSizeF() + 1);
    m_previewTitle->setFont(bold);
    m_previewImage = new QLabel(preview);
    m_previewImage->setFixedSize(kPreviewImageW, kPreviewImageH);
    m_previewImage->setAlignment(Qt::AlignCenter);
    m_previewImage->hide();
    m_previewText = new QLabel(preview);
    m_previewText->setWordWrap(true);
    m_previewText->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    previewLayout->addWidget(m_previewPath);
    previewLayout->addWidget(m_previewTitle);
    previewLayout->addWidget(m_previewImage, 0, Qt::AlignLeft);
    previewLayout->addWidget(m_previewText, 1);
    midLayout->addWidget(preview, 4);
    mainLayout->addLayout(midLayout, 1);

    m_hintLabel = new QLabel(card);
    m_hintLabel->setEnabled(false);
    mainLayout->addWidget(m_hintLabel);
}

void SnippetSearchPopup::retranslateUi() {
    m_searchEdit->setPlaceholderText(tr("Search snippets (title / text / keyword / folder)"));
    m_hintLabel->setText(tr("↑↓ / Hover to preview  ·  Enter / Click to paste  ·  Drag to another window  ·  Esc to close"));
}

void SnippetSearchPopup::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::LanguageChange) retranslateUi();
    if (event->type() == QEvent::ActivationChange && isVisible() && !isActiveWindow())
        m_hideTimer.start(kBlurHideDelayMs);
}

void SnippetSearchPopup::showPopupAfterPrefix(int prefixLength) {
    open(true);
    m_erasePrefixChars = prefixLength;
}

void SnippetSearchPopup::showPopup() {
    open(false);
}

void SnippetSearchPopup::open(bool followTyping) {
    m_erasePrefixChars = 0;
    m_queryLength = 0;
    m_queryMode = followTyping;
    setWindowFlag(Qt::WindowDoesNotAcceptFocus, followTyping);
    setAttribute(Qt::WA_ShowWithoutActivating, followTyping);
    m_searchEdit->setReadOnly(followTyping);
    m_searchEdit->setFocusPolicy(followTyping ? Qt::NoFocus : Qt::StrongFocus);

    const ForegroundWindow::Handle foreground = ForegroundWindow::current();
    if (foreground && !isVisible()) m_target = foreground;

    const QPoint cursor = QCursor::pos();
    QScreen* screen = QGuiApplication::screenAt(cursor);
    if (!screen) screen = QGuiApplication::primaryScreen();
    const QRect area = screen->availableGeometry();
    move(qBound(area.left(), cursor.x(), area.right() - width()),
         qBound(area.top(), cursor.y(), area.bottom() - height()));

    m_hideTimer.stop();
    m_searchEdit->clear();
    refreshList();

    show();
    if (followTyping) {
        m_idleTimer.start();
        m_mouseWasDown = ForegroundWindow::isMouseButtonDown();
        m_outsideClickTimer.start();
        return;
    }
    m_idleTimer.stop();
    m_outsideClickTimer.stop();
    raise();
    activateWindow();
    ForegroundWindow::bringToFront(winId());
    m_searchEdit->setFocus();
}

void SnippetSearchPopup::setQuery(const QString& query) {
    if (!m_queryMode || !isVisible()) return;
    m_queryLength = query.size();
    m_searchEdit->setText(query);
    m_idleTimer.start();
}

void SnippetSearchPopup::navigate(int key) {
    if (!m_queryMode || !isVisible()) return;
    m_idleTimer.start();
    switch (key) {
    case Qt::Key_Down:   moveSelection(1); break;
    case Qt::Key_Up:     moveSelection(-1); break;
    case Qt::Key_Return: triggerPaste(m_listView->currentIndex()); break;
    default:             hidePopup(); break;   // Esc、退格删到前缀、光标移动等：放弃
    }
}

void SnippetSearchPopup::hidePopup() {
    m_idleTimer.stop();
    m_hideTimer.stop();
    m_outsideClickTimer.stop();
    const bool wasVisible = isVisible();
    hide();
    if (wasVisible) emit closed();
}

void SnippetSearchPopup::refreshList() {
    m_model->clear();

    // 命中顺序与树一致（先本目录条目，再子目录），按目录路径变化插入各级目录行，列表就是一棵缩进的树
    auto hits = m_store->search(m_searchEdit->text(), true);
    if (hits.size() > kMaxResults) hits.resize(kMaxResults);

    QStringList shown;
    for (const auto& hit : hits) {
        const QStringList& parts = hit.trailNames;
        const QStringList& keys = hit.trailKeys;
        int common = 0;
        while (common < shown.size() && common < keys.size() && shown[common] == keys[common]) ++common;
        for (int depth = common; depth < parts.size(); ++depth) {
            auto* header = new QStandardItem(parts[depth]);
            header->setEditable(false);
            header->setSelectable(false);
            header->setData(true, kHeaderRole);
            header->setData(depth, kDepthRole);
            m_model->appendRow(header);
        }
        shown = keys;

        auto* row = new QStandardItem(hit.item->title);
        row->setData(hit.item->keyword, kKeywordRole);
        row->setData(hit.item->id, IdRole);
        row->setData(hit.trail, TrailRole);
        row->setData(static_cast<int>(parts.size()), kDepthRole);
        row->setEditable(false);
        m_model->appendRow(row);
    }

    if (hits.isEmpty()) {
        auto* empty = new QStandardItem(tr("No matching snippets"));
        empty->setEditable(false);
        empty->setSelectable(false);
        m_model->appendRow(empty);
    }

    QModelIndex first;
    for (int r = 0; r < m_model->rowCount(); ++r) {
        if (m_model->index(r, 0).flags() & Qt::ItemIsSelectable) { first = m_model->index(r, 0); break; }
    }
    m_listView->setCurrentIndex(first);
    updatePreview(first);
}

void SnippetSearchPopup::updatePreview(const QModelIndex& index) {
    m_previewImage->clear();
    m_previewImage->hide();
    m_previewText->clear();
    m_previewPath->clear();
    m_previewTitle->clear();

    const QString id = index.isValid() ? index.data(IdRole).toString() : QString();
    SnippetItem* item = id.isEmpty() ? nullptr : m_store->findItemById(id);
    if (!item) return;

    const QString imagePath = m_store->resolveImagePath(item->imagePath);
    const bool remote = imagePath.startsWith("http://") || imagePath.startsWith("https://");
    const bool hasImage = !imagePath.isEmpty() && (remote || QFileInfo::exists(imagePath));

    m_previewPath->setText(index.data(TrailRole).toString());
    m_previewTitle->setText(item->title);

    if (hasImage) {
        m_previewImage->show();
        if (remote) {
            m_previewImage->setText(tr("Remote image, downloaded when pasted"));
        } else {
            auto cached = m_previewCache.constFind(imagePath);
            if (cached == m_previewCache.constEnd()) {
                // 解码时直接缩到预览框大小，不把大图整张载入再缩小
                const qreal dpr = devicePixelRatioF();
                QImageReader reader(imagePath);
                reader.setAutoTransform(true);
                const QSize src = reader.size();
                if (src.isValid()) reader.setScaledSize(src.scaled(QSize(kPreviewImageW, kPreviewImageH) * dpr, Qt::KeepAspectRatio));
                const QImage image = reader.read();
                QPixmap pixmap;
                if (!image.isNull()) {
                    pixmap = QPixmap::fromImage(image);
                    pixmap.setDevicePixelRatio(dpr);
                }
                if (m_previewCache.size() > 40) m_previewCache.clear();
                cached = m_previewCache.insert(imagePath, pixmap);
            }
            if (cached->isNull()) m_previewImage->setText(tr("Failed to load image"));
            else m_previewImage->setPixmap(*cached);
        }
    }
    QString preview = item->text.left(380);
    if (!item->filePath.isEmpty()) {
        const QString attachment = tr("File: %1").arg(QFileInfo(item->filePath).fileName());
        preview = preview.isEmpty() ? attachment : attachment + '\n' + preview;
    }
    m_previewText->setText(preview);
    m_previewText->setToolTip(item->filePath);
}

void SnippetSearchPopup::moveSelection(int delta) {
    const int rows = m_model->rowCount();
    if (rows == 0) return;
    int row = m_listView->currentIndex().isValid() ? m_listView->currentIndex().row() : (delta > 0 ? -1 : 0);
    for (int i = 0; i < rows; ++i) {
        row = (row + delta + rows) % rows;
        const QModelIndex next = m_model->index(row, 0);
        if (!(next.flags() & Qt::ItemIsSelectable)) continue;
        m_listView->setCurrentIndex(next);
        m_listView->scrollTo(next);
        return;
    }
}

void SnippetSearchPopup::triggerPaste(const QModelIndex& index) {
    if (!index.isValid()) return;
    const QString id = index.data(IdRole).toString();
    if (id.isEmpty()) return;

    const int erase = m_erasePrefixChars + m_queryLength;
    hidePopup();
    ForegroundWindow::restore(m_target);
    QTimer::singleShot(kPasteDelayMs, m_paster, [paster = m_paster, id, erase]() {
        PrefixWatcher::eraseTyped(erase);
        paster->paste(id);
    });
}

void SnippetSearchPopup::startDrag(const QModelIndex& index) {
    const QString id = index.data(IdRole).toString();
    if (id.isEmpty()) return;
    QMimeData* mime = m_paster->createDragMime(id);
    if (!mime) return;

    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    const QRect rowRect = m_listView->visualRect(index);
    drag->setPixmap(m_listView->viewport()->grab(rowRect));
    drag->setHotSpot(m_dragStartPos - rowRect.topLeft());
    m_dragged = true;

    // 拖动期间不能 hide（源窗口隐藏后拖动可能当场结束）；又不能盖住放置目标，所以只留 1 像素可见（空区域等于清除遮罩）
    m_dragging = true;
    setMask(QRegion(0, 0, 1, 1));
    const Qt::DropAction result = drag->exec(Qt::CopyAction);
    m_dragging = false;
    clearMask();

    if (result == Qt::IgnoreAction) {
        activateWindow();
        m_searchEdit->setFocus();
        return;
    }
    m_store->incrementUseCount(id);
    hidePopup();
}

bool SnippetSearchPopup::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_listView->viewport()) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            m_dragged = false;
            m_dragStartPos = mouse->position().toPoint();
            m_dragIndex = mouse->button() == Qt::LeftButton ? QPersistentModelIndex(m_listView->indexAt(m_dragStartPos))
                                                            : QPersistentModelIndex();
        } else if (event->type() == QEvent::MouseMove && m_dragIndex.isValid()) {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if ((mouse->buttons() & Qt::LeftButton)
                && (mouse->position().toPoint() - m_dragStartPos).manhattanLength() >= QApplication::startDragDistance()) {
                const QModelIndex index = m_dragIndex;
                m_dragIndex = QPersistentModelIndex();
                startDrag(index);
                return true;
            }
        }
        return QWidget::eventFilter(watched, event);
    }
    if ((watched == m_searchEdit || watched == m_listView) && event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        switch (keyEvent->key()) {
        case Qt::Key_Down:
            moveSelection(1);
            return true;
        case Qt::Key_Up:
            moveSelection(-1);
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            triggerPaste(m_listView->currentIndex());
            return true;
        case Qt::Key_Escape:
            hidePopup();
            return true;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}
