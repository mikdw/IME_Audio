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
constexpr int kMaxCachedWords = 50000;
constexpr int kTagPadX = 4;
constexpr int kTagGap = 6;

// 破折号、引号、省略号这类中西文共用的标点，挨着汉字时会换用中文字体而变宽，单独量的宽度不作数
bool widthDependsOnNeighbours(QStringView text)
{
    for (const QChar c : text) {
        if (c.unicode() >= 0x80 && c.unicode() < 0x3000 && c.script() == QChar::Script_Common) return true;
    }
    return false;
}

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
QString languageTag(const QString& code) {
    const char* text = nullptr;
    if (code == QLatin1String("zh")) text = QT_TRANSLATE_NOOP("TranscriptLineDelegate", "ZH");
    else if (code == QLatin1String("en")) text = QT_TRANSLATE_NOOP("TranscriptLineDelegate", "EN");
    else if (code == QLatin1String("tl")) text = QT_TRANSLATE_NOOP("TranscriptLineDelegate", "TL");
    else if (code == QLatin1String("hi")) text = QT_TRANSLATE_NOOP("TranscriptLineDelegate", "HI");
    return text ? QCoreApplication::translate("TranscriptLineDelegate", text) : QString();
}

QFont tagFont(QFont font) {
    if (font.pointSizeF() > 0) font.setPointSizeF(font.pointSizeF() * 0.8);
    else font.setPixelSize(qMax(1, qRound(font.pixelSize() * 0.8)));
    return font;
}
constexpr int kTextFlags = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap;
}

TranscriptLineDelegate::TranscriptLineDelegate(QListView* view)
    : QStyledItemDelegate(view)
    , m_view(view)
{
    view->installEventFilter(this);
}

bool TranscriptLineDelegate::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != m_view) return QStyledItemDelegate::eventFilter(watched, event);
    if (event->type() == QEvent::LanguageChange) m_tagWidth = -1;   // 标签的文字随界面语言变
    return false;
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

int TranscriptLineDelegate::tagWidth(const QModelIndex& index) const
{
    if (index.data(TranscriptLineModel::LanguageRole).toString().isEmpty()) return 0;
    // 量行高时每行都要问，记下来
    if (m_tagWidth >= 0 && m_view->font() == m_tagWidthFont) return m_tagWidth;
    m_tagWidthFont = m_view->font();
    // 四种语言按最宽的那个留位，各行的原文才能对齐
    const QFontMetrics fm(tagFont(m_view->font()));
    int widest = 0;
    for (const char* code : { "zh", "en", "tl", "hi" })
        widest = qMax(widest, fm.horizontalAdvance(languageTag(QLatin1String(code))));
    m_tagWidth = widest + 2 * kTagPadX + kTagGap;
    return m_tagWidth;
}

void TranscriptLineDelegate::drawTag(QPainter* p, const QRect& original, const QModelIndex& index, const QPalette& pal) const
{
    const int width = tagWidth(index);
    if (width == 0) return;
    // 原文在自己的矩形里垂直居中，标签对着它的第一行
    const int text = textHeight(original.width(), index.data().toString());
    const int line = m_view->fontMetrics().height();
    const int top = original.top() + qMax(0, (original.height() - text) / 2);
    const QFont font = tagFont(m_view->font());
    const int height = qMin(line, QFontMetrics(font).height() + 2);
    const QRect box(original.left() - width, top + (line - height) / 2, width - kTagGap, height);
    // 底色和字都从文字颜色来，三种主题和悬浮窗的深浅底色上都看得清
    QColor fill = pal.color(QPalette::Text);
    fill.setAlpha(32);
    QColor ink = pal.color(QPalette::Text);
    ink.setAlpha(200);
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(Qt::NoPen);
    p->setBrush(fill);
    p->drawRoundedRect(box, 3, 3);
    p->setFont(font);
    p->setPen(ink);
    p->drawText(box, Qt::AlignCenter, languageTag(index.data(TranscriptLineModel::LanguageRole).toString()));
    p->restore();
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
        // 每加一句列表都要重问所有行的高度，不记下来的话几千行的稿子每句都会卡住界面
        // 上限跟着稿子走（每行原文、译文各一条，留一倍余量），否则超长的稿子每次都整个清空
        const int rows = m_view->model() ? m_view->model()->rowCount() : 0;
        if (m_view->font() != m_heightFont || m_heights.size() > qMax(kMaxCachedTexts, rows * 4)) {
            m_heightFont = m_view->font();
            m_heights.clear();
        }
        const auto key = qMakePair(text, width);
        if (const auto it = m_heights.constFind(key); it != m_heights.constEnd()) return *it;
        const int height = m_view->fontMetrics().boundingRect(QRect(0, 0, width, INT_MAX), kTextFlags, text).height();
        m_heights.insert(key, height);
        return height;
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
    if (m_pieces.size() >= kMaxCachedTexts || m_words.size() >= kMaxCachedWords) {
        m_pieces.clear();
        m_words.clear();
    }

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
    const QList<Piece>& words = pieces(text);
    const QFontMetricsF fm(m_measureFont);
    // 一整段比一行还宽（长网址）：按字素切，组合记号、代理对、拼成一个的表情不能拆开
    QList<Piece> units;
    for (const Piece& piece : words) {
        if (piece.ink <= width) {
            units.append(piece);
            continue;
        }
        const QString word = text.mid(piece.start, piece.length);
        QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, word);
        int from = 0;
        for (int to = finder.toNextBoundary(); to >= 0; to = finder.toNextBoundary()) {
            const qreal advance = fm.horizontalAdvance(word.mid(from, to - from));
            units.append({ piece.start + from, to - from, advance, advance, piece.height, from == 0 });
            from = to;
        }
    }

    QList<Line> lines;
    const auto lengthOf = [&units](int first, int end) {
        return units[end - 1].start + units[end - 1].length - units[first].start;
    };
    for (int first = 0; first < units.size();) {
        int end = first;
        qreal used = 0;
        while (end < units.size() && (end == first || (!units[end].head && used + units[end].ink <= width)))
            used += units[end++].advance;
        // 逐段相加可能比整行排版窄，这样的行整行量一次，放不下就往下一行挪
        while (end > first + 1) {
            QStringView line = QStringView(text).mid(units[first].start, lengthOf(first, end));
            while (!line.isEmpty() && line.back().isSpace()) line.chop(1);
            if (!widthDependsOnNeighbours(line) || fm.horizontalAdvance(line.toString()) <= width) break;
            --end;
        }
        Line line{ units[first].start, lengthOf(first, end), 0 };
        for (int i = first; i < end; ++i) line.height = qMax(line.height, units[i].height);
        lines.append(line);
        first = end;
    }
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
    const int tag = tagWidth(index);
    if (!m_stacked) return columnRect(row, false).adjusted(tag, 0, 0, 0);
    QRect r = textRect(row).adjusted(tag, 0, 0, 0);
    if (!index.data(TranscriptLineModel::TranslationRole).toString().isEmpty())
        r.setHeight(textHeight(r.width(), index.data().toString()));
    return r;
}

QRect TranscriptLineDelegate::translationRect(const QRect& row, const QModelIndex& index) const
{
    if (!m_stacked) return columnRect(row, true);
    QRect r = textRect(row).adjusted(tagWidth(index), 0, 0, 0);   // 译文和原文左边对齐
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
    const int tag = tagWidth(index);
    int height;
    if (m_stacked) {
        const int w = qMax(1, textRect(probe).width() - tag);
        height = textHeight(w, text) + (translation.isEmpty() ? 0 : kStackGap + textHeight(w, translation));
    } else {
        height = qMax(textHeight(qMax(1, columnRect(probe, false).width() - tag), text),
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
    drawTag(p, originalRect(r, index), index, pal);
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
