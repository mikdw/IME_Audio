#pragma once
#include <QHash>
#include <QPalette>
#include <QStyledItemDelegate>
#include <optional>

class QListView;

class TranscriptLineDelegate : public QStyledItemDelegate
{
public:
    explicit TranscriptLineDelegate(QListView* view);

    void setShowTime(bool show) { m_showTime = show; }
    // 上下：同一句原文在上、译文在下；否则左右两栏
    void setStacked(bool stacked) { m_stacked = stacked; }
    void setShowVoice(bool show) { m_showVoice = show; }
    // 悬浮窗用的紧凑只读样式：没有选行栏和悬停底色，行高只跟文字走（字号取视图字体，不跟界面字号），
    // 颜色用给定的调色板。长稿子拖动改尺寸时每一行都要重新量高：用 Qt 的自动换行量几千行要大半秒，
    // 这种样式下改成按词缓存宽度、自己断行，画的时候也照同样的断行画
    void setCompact(const QPalette& palette) { m_compactPalette = palette; }
    // 紧凑样式的一行。行高保留小数，整句加完再进位：逐行取整的话几行下来就比 Qt 排出来的矮几像素
    struct Line { int start = 0, length = 0; qreal height = 0; };
    QList<Line> wrap(const QString& text, int width) const;
    // 断行缓存只为改尺寸时少重复量，换了稿子或攒得太多就整个丢掉
    static constexpr int kMaxCachedTexts = 20000;
    void clearCache() { m_pieces.clear(); m_words.clear(); m_heights.clear(); }
    int cachedTexts() const { return int(m_pieces.size()); }

    // 点在行内哪个区域
    enum class Hit { None, Gutter, Original, Translation };
    Hit hitTest(const QRect& row, const QPoint& pos, const QModelIndex& index) const;
    // 原文 / 译文的矩形
    QRect sideRect(const QRect& row, bool translation, const QModelIndex& index) const {
        return translation ? translationRect(row, index) : originalRect(row, index);
    }
    int dividerX(int viewportWidth) const;

    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex& index) const override;
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const override;

    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    // 文字区先扣掉左侧选行栏，再平分成原文、译文两栏
    QRect gutterRect(const QRect& row) const;
    QRect textRect(const QRect& row) const;
    QRect columnRect(const QRect& row, bool right) const;
    QRect originalRect(const QRect& row, const QModelIndex& index) const;
    QRect translationRect(const QRect& row, const QModelIndex& index) const;
    int textHeight(int width, const QString& text) const;
    int leftOffset() const;
    // 语言小标签占掉的宽度：原文让出这么多；没有语言代码的行为 0，外观和没有这个功能时一样
    int tagWidth(const QModelIndex& index) const;
    void drawTag(QPainter* p, const QRect& original, const QModelIndex& index, const QPalette& pal) const;

    QListView* m_view;
    bool m_showTime = false;
    int padY() const;
    bool m_stacked = false;
    bool m_showVoice = false;
    std::optional<QPalette> m_compactPalette;
    // 紧凑样式的断行缓存。一段是两个可断点之间的文字：advance 含尾随空格，ink 不含
    // head：超宽的段按字拆开后的第一个字，另起一行
    struct Piece { int start = 0, length = 0; qreal ink = 0, advance = 0, height = 0; bool head = false; };
    const QList<Piece>& pieces(const QString& text) const;
    void drawWrapped(QPainter* p, const QRect& rect, const QString& text) const;
    mutable QHash<QString, QList<Piece>> m_pieces;   // 整句 → 各段
    mutable QHash<QString, Piece> m_words;           // 段的文字 → 宽高（词和汉字大量重复）
    mutable QFont m_measureFont;
    mutable QHash<QPair<QString, int>, int> m_heights;   // 普通样式：文字和宽度 → 高度
    mutable QFont m_heightFont;
    mutable int m_tagWidth = -1;
    mutable QFont m_tagWidthFont;
};
