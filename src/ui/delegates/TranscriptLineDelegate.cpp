#include "TranscriptLineDelegate.h"
#include "ui/models/TranscriptLineModel.h"
#include "ui/controls/UiFont.h"
#include <QCoreApplication>
#include <QListView>
#include <QPainter>
#include <QTextBoundaryFinder>
#include <QTextLayout>
#include <QtMath>

namespace {
constexpr int kMinRowHeight = 28;
constexpr int kPadX = 8;
constexpr int kPadY = 5;
constexpr int kTimeWidth = 64;
constexpr int kGutterWidth = 24;   // 不显示时间戳时选行栏的宽度
constexpr int kColumnGap = 16;
constexpr int kStackGap = 3;
constexpr int kStackPadY = 10;    // 上下排列时句与句之间要比句内两行离得更开
constexpr int kCompactPadY = 6;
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
    if (m_compactPalette) return kCompactPadY;
    return m_stacked ? kStackPadY : kPadY;
}

int TranscriptLineDelegate::leftOffset() const
{
    if (m_showTime) return kPadX + UiFont::px(kTimeWidth) + kPadX;
    return m_compactPalette ? kPadX : kGutterWidth;
}

QRect TranscriptLineDelegate::gutterRect(const QRect& row) const
{
    return QRect(row.left(), row.top(), leftOffset(), row.height());
}

QRect TranscriptLineDelegate::textRect(const QRect& row) const
{
    const int left = row.left() + leftOffset();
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
    if (!m_compactPalette) {
        return m_view->fontMetrics().boundingRect(QRect(0, 0, width, INT_MAX), kTextFlags, text).height();
    }
    qreal height = 0;
    for (const Line& line : wrap(text, width)) height += line.height;
    return qCeil(height);
}

const QList<TranscriptLineDelegate::Piece>& TranscriptLineDelegate::pieces(const QString& text) const
{
    if (m_view->font() != m_measureFont) {
        m_measureFont = m_view->font();
        m_pieces.clear();
        m_words.clear();
    }
    auto it = m_pieces.find(text);
    if (it != m_pieces.end()) return *it;

    const QFontMetricsF fm(m_measureFont);
    const auto measured = [&](const QString& word) {
        auto found = m_words.find(word);
        if (found == m_words.end()) {
            Piece piece;
            piece.advance = fm.horizontalAdvance(word);
            int end = word.size();
            while (end > 0 && word.at(end - 1).isSpace()) --end;
            piece.ink = end == word.size() ? piece.advance : fm.horizontalAdvance(word.left(end));
            // 中文走后备字体，行高比西文字体大
            // 行高和 Qt 自动换行用同一个来源（QTextLine），QFontMetrics 报的行距会偏小一点
            QTextLayout layout(word, m_measureFont);
            layout.beginLayout();
            const QTextLine first = layout.createLine();
            layout.endLayout();
            piece.height = first.isValid() ? first.height() + qMax(0.0, first.leading()) : fm.lineSpacing();
            found = m_words.insert(word, piece);
        }
        return *found;
    };
    QList<Piece> list;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Line, text);
    int start = 0;
    for (int end = finder.toNextBoundary(); end >= 0; end = finder.toNextBoundary()) {
        Piece piece = measured(text.mid(start, end - start));
        piece.start = start;
        piece.length = end - start;
        list.append(piece);
        start = end;
    }
    return *m_pieces.insert(text, list);
}

QList<TranscriptLineDelegate::Line> TranscriptLineDelegate::wrap(const QString& text, int width) const
{
    QList<Line> lines;
    Line line;
    qreal used = 0;
    const auto flush = [&]() {
        if (line.length > 0) lines.append(line);
        line = Line{ line.start + line.length, 0, 0 };
        used = 0;
    };
    const auto take = [&](int length, qreal advance, qreal height) {
        line.length += length;
        used += advance;
        line.height = qMax(line.height, height);
    };
    for (const Piece& piece : pieces(text)) {
        if (used + piece.ink > width) flush();
        if (piece.ink <= width) {
            take(piece.length, piece.advance, piece.height);
            continue;
        }
        // 一整段比一行还宽（长网址）：按字切
        const QFontMetricsF fm(m_measureFont);
        const QStringView word = QStringView(text).mid(piece.start, piece.length);
        for (int i = 0; i < word.size();) {
            const int n = word.at(i).isHighSurrogate() && i + 1 < word.size() ? 2 : 1;
            const qreal advance = fm.horizontalAdvance(word.mid(i, n).toString());
            if (line.length > 0 && used + advance > width) flush();
            take(n, advance, piece.height);
            i += n;
        }
    }
    flush();
    if (lines.isEmpty()) lines.append({ 0, 0, qreal(m_view->fontMetrics().height()) });
    return lines;
}

void TranscriptLineDelegate::drawWrapped(QPainter* p, const QRect& rect, const QString& text) const
{
    if (!m_compactPalette) {
        p->drawText(rect, kTextFlags, text);
        return;
    }
    qreal y = rect.top();
    for (const Line& line : wrap(text, rect.width())) {
        // 多给几像素：逐段相加的宽度和整行排版可能差零点几像素
        p->drawText(QRectF(rect.left(), y, rect.width() + 4, line.height),
                    Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, text.mid(line.start, line.length));
        y += line.height;
    }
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
    return QSize(width, qMax(m_compactPalette ? 0 : UiFont::px(kMinRowHeight), height + 2 * padY()));
}

void TranscriptLineDelegate::paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const
{
    const QPalette& pal = m_compactPalette ? *m_compactPalette : opt.palette;
    const bool hovered = !m_compactPalette && (opt.state & QStyle::State_MouseOver);
    const bool selected = opt.state & QStyle::State_Selected;
    const QRect r = opt.rect;
    p->save();
    // 视口会套上全局 QSS 的字体，量行高用的是视图字体，画也得用同一个
    if (m_compactPalette) p->setFont(m_view->font());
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
    drawWrapped(p, originalRect(r, index), index.data().toString());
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
    if (!translation.isEmpty()) drawWrapped(p, translationRect(r, index), translation);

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
