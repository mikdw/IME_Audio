#include "TranscriptLineDelegate.h"
#include "ui/models/TranscriptLineModel.h"
#include "ui/controls/UiFont.h"
#include <QCoreApplication>
#include <QListView>
#include <QPainter>

namespace {
constexpr int kMinRowHeight = 28;
constexpr int kPadX = 8;
constexpr int kPadY = 5;
constexpr int kTimeWidth = 64;
constexpr int kGutterWidth = 24;   // 不显示时间戳时选行栏的宽度
constexpr int kColumnGap = 16;
constexpr int kStackGap = 3;
constexpr int kStackPadY = 10;    // 上下排列时句与句之间要比句内两行离得更开
constexpr int kVoiceWidth = 84;

QString voiceLabel(VoiceState state)
{
    const char* text = nullptr;
    switch (state) {
    case VoiceState::None:         return {};
    case VoiceState::Synthesizing: text = QT_TRANSLATE_NOOP("TranscriptLineDelegate", "Synthesizing"); break;
    case VoiceState::Playing:      text = QT_TRANSLATE_NOOP("TranscriptLineDelegate", "Playing"); break;
    case VoiceState::Done:         text = QT_TRANSLATE_NOOP("TranscriptLineDelegate", "Played"); break;
    case VoiceState::Failed:       text = QT_TRANSLATE_NOOP("TranscriptLineDelegate", "Failed"); break;
    }
    return QCoreApplication::translate("TranscriptLineDelegate", text);
}
constexpr int kTextFlags = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap;
}

TranscriptLineDelegate::TranscriptLineDelegate(QListView* view)
    : QStyledItemDelegate(view)
    , m_view(view)
{
}

int TranscriptLineDelegate::padY() const
{
    return m_stacked ? kStackPadY : kPadY;
}

static int textLeftOffset(bool showTime)
{
    return showTime ? kPadX + UiFont::px(kTimeWidth) + kPadX : kGutterWidth;
}

QRect TranscriptLineDelegate::gutterRect(const QRect& row) const
{
    return QRect(row.left(), row.top(), textLeftOffset(m_showTime), row.height());
}

QRect TranscriptLineDelegate::textRect(const QRect& row) const
{
    const int left = row.left() + textLeftOffset(m_showTime);
    const int right = row.right() - kPadX - (m_showVoice ? UiFont::px(kVoiceWidth) : 0);
    return QRect(left, row.top() + padY(), qMax(1, right - left), row.height() - 2 * padY());
}

TranscriptLineDelegate::Hit TranscriptLineDelegate::hitTest(const QRect& row, const QPoint& pos, const QModelIndex& index) const
{
    if (!row.contains(pos)) return Hit::None;
    if (gutterRect(row).contains(pos)) return Hit::Gutter;
    if (m_stacked) {
        const bool hasTranslation = !index.data(TranscriptLineModel::TranslationRole).toString().isEmpty();
        return hasTranslation && pos.y() >= translationRect(row, index).top() ? Hit::Translation : Hit::Original;
    }
    return pos.x() <= dividerX(row.width()) + row.left() ? Hit::Original : Hit::Translation;
}

int TranscriptLineDelegate::dividerX(int viewportWidth) const
{
    const QRect row(0, 0, viewportWidth, 1);
    return (columnRect(row, false).right() + columnRect(row, true).left()) / 2;
}

QRect TranscriptLineDelegate::columnRect(const QRect& row, bool right) const
{
    const QRect all = textRect(row);
    const int half = (all.width() - kColumnGap) / 2;
    return QRect(right ? all.right() - half + 1 : all.left(), all.top(), qMax(1, half), all.height());
}

int TranscriptLineDelegate::textHeight(int width, const QString& text) const
{
    return m_view->fontMetrics().boundingRect(QRect(0, 0, width, INT_MAX), kTextFlags, text).height();
}

QRect TranscriptLineDelegate::originalRect(const QRect& row, const QModelIndex& index) const
{
    if (!m_stacked) return columnRect(row, false);
    QRect r = textRect(row);
    if (!index.data(TranscriptLineModel::TranslationRole).toString().isEmpty())
        r.setHeight(textHeight(r.width(), index.data().toString()));
    return r;
}

QRect TranscriptLineDelegate::translationRect(const QRect& row, const QModelIndex& index) const
{
    if (!m_stacked) return columnRect(row, true);
    QRect r = textRect(row);
    r.setTop(originalRect(row, index).bottom() + 1 + kStackGap);
    return r;
}

QSize TranscriptLineDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const
{
    // QListView 计算行高时 opt.rect 不带宽度，按视口宽度换行
    const int width = m_view->viewport()->width();
    const QRect probe(0, 0, width, UiFont::px(kMinRowHeight));
    const QString text = index.data().toString();
    const QString translation = index.data(TranscriptLineModel::TranslationRole).toString();
    int height;
    if (m_stacked) {
        const int w = textRect(probe).width();
        height = textHeight(w, text) + (translation.isEmpty() ? 0 : kStackGap + textHeight(w, translation));
    } else {
        height = qMax(textHeight(columnRect(probe, false).width(), text),
                      textHeight(columnRect(probe, true).width(), translation));
    }
    return QSize(width, qMax(UiFont::px(kMinRowHeight), height + 2 * padY()));
}

void TranscriptLineDelegate::paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const
{
    const QPalette& pal = opt.palette;
    const bool hovered = opt.state & QStyle::State_MouseOver;
    const bool selected = opt.state & QStyle::State_Selected;
    const QRect r = opt.rect;
    p->save();
    if (selected || hovered) {
        QColor bg = pal.color(QPalette::Highlight);
        bg.setAlpha(selected ? 70 : 40);
        p->fillRect(r, bg);
    }

    if (m_showTime) {
        p->setPen(pal.color(QPalette::PlaceholderText));
        const QRect timeRect(r.left() + kPadX, r.top() + padY(), UiFont::px(kTimeWidth),
                             UiFont::px(kMinRowHeight) - 2 * kPadY);
        p->drawText(timeRect, Qt::AlignLeft | Qt::AlignVCenter,
                    index.data(TranscriptLineModel::TimeRole).toString());
    }

    const QString translation = index.data(TranscriptLineModel::TranslationRole).toString();
    QColor original = pal.color(QPalette::Text);
    // 上下排列时原文压暗，让译文更醒目
    if (m_stacked && !translation.isEmpty()) original.setAlpha(140);
    p->setPen(original);
    p->drawText(originalRect(r, index), kTextFlags, index.data().toString());
    if (m_stacked) {
        QColor separator = pal.color(QPalette::PlaceholderText);
        separator.setAlpha(90);
        p->setPen(QPen(separator, 1, Qt::DashLine));
        p->drawLine(r.left() + kPadX, r.bottom(), r.right() - kPadX, r.bottom());
        p->setPen(pal.color(QPalette::Text));
    } else {
        // 译文用链接色，随 light / gray / dark 主题变化；两栏之间一条淡竖线
        QColor divider = pal.color(QPalette::PlaceholderText);
        divider.setAlpha(60);
        const int x = r.left() + dividerX(r.width());
        p->setPen(divider);
        p->drawLine(x, r.top() + kPadY, x, r.bottom() - kPadY);
        p->setPen(pal.color(QPalette::Link));
    }
    if (!translation.isEmpty()) p->drawText(translationRect(r, index), kTextFlags, translation);

    if (m_showVoice) {
        const auto state = static_cast<VoiceState>(index.data(TranscriptLineModel::VoiceRole).toInt());
        QColor color = pal.color(QPalette::PlaceholderText);
        if (state == VoiceState::Playing) color = pal.color(QPalette::Link);
        else if (state == VoiceState::Done) color = QColor(0x3f, 0xa3, 0x5b);
        else if (state == VoiceState::Failed) color = QColor(0xd9, 0x53, 0x4f);
        p->setPen(color);
        p->drawText(QRect(r.right() - UiFont::px(kVoiceWidth), r.top(), UiFont::px(kVoiceWidth) - kPadX, r.height()),
                    Qt::AlignRight | Qt::AlignVCenter, voiceLabel(state));
    }

    // 选行栏：选中时画一个实心点，提示"这一栏是用来选行的"
    if (selected && !m_showTime) {
        p->setPen(Qt::NoPen);
        p->setBrush(pal.color(QPalette::Highlight));
        p->setRenderHint(QPainter::Antialiasing);
        p->drawEllipse(QPoint(r.left() + kGutterWidth / 2, r.center().y()), 3, 3);
    }
    p->restore();
}
