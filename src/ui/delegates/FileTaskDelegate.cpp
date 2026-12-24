#include "FileTaskDelegate.h"
#include "ui/models/FileTaskModel.h"
#include "ui/controls/UiFont.h"
#include <QPainter>
#include <QPainterPath>
#include <QDateTime>

namespace {
constexpr int kTileWidth = 176;
constexpr int kTileHeight = 130;
constexpr int kTileGap = 10;
constexpr int kCardRadius = 8;
const QColor kSuccessColor(46, 160, 67);
const QColor kFailedColor(218, 54, 51);
}

QSize FileTaskDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const
{
    return QSize(UiFont::px(kTileWidth), UiFont::px(kTileHeight));
}

void FileTaskDelegate::paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const
{
    using State = FileTask::State;
    const auto state = static_cast<State>(index.data(FileTaskModel::StateRole).toInt());
    const bool selected = opt.state & QStyle::State_Selected;
    const QPalette& pal = opt.palette;

    p->save();
    p->setRenderHint(QPainter::Antialiasing);

    const QRect card = opt.rect.adjusted(kTileGap, kTileGap, -kTileGap, -kTileGap - 6);
    // 卡片底比外层明显亮一档，边框用文字色的半透明描边：深色主题是浅色线、浅色主题是深色线，两种都看得清
    // Base 在深色主题下是纯黑，会显得发黑，所以不用它
    QColor bg = pal.color(QPalette::Window).lighter(120);
    QColor border = pal.color(QPalette::Text);
    border.setAlpha(60);
    if (selected) {
        border = pal.color(QPalette::Highlight);
        bg = border;
        bg.setAlpha(36);
    }
    p->setBrush(bg);
    p->setPen(QPen(border, selected ? 2 : 1));
    p->drawRoundedRect(QRectF(card).adjusted(0.5, 0.5, -0.5, -0.5), kCardRadius, kCardRadius);

    QString glyph;
    QColor glyphColor = pal.color(QPalette::PlaceholderText);
    switch (state) {
    case State::Done:         glyph = QStringLiteral("✓"); glyphColor = kSuccessColor; break;
    case State::Failed:       glyph = QStringLiteral("✗"); glyphColor = kFailedColor;  break;
    case State::NoSpeech:     glyph = QStringLiteral("—"); break;
    case State::Pending:      glyph = QStringLiteral("○"); break;
    case State::Decoding:
    case State::Downloading:
    case State::DownloadingModel:
    case State::Separating:
    case State::Transcribing: break;
    }
    constexpr int kPad = 10;
    const int kIconWidth = UiFont::px(40);
    const QRect iconRect(card.right() - kPad - kIconWidth, card.top() + UiFont::px(50), kIconWidth, UiFont::px(18));
    bool percent = false;
    // 下载和转录都是"已完成/总数"；下载在拿到第一条进度前 total 为 0，按未知进度处理
    const int progressTotal = index.data(FileTaskModel::TotalRole).toInt();
    const bool determinate = state == State::Transcribing
                             || ((state == State::Downloading || state == State::DownloadingModel
                                  || state == State::Separating) && progressTotal > 0);
    if (determinate) {
        const int total = progressTotal;
        const int done = index.data(FileTaskModel::ProgressRole).toInt();
        glyph = QStringLiteral("%1%").arg(total > 0 ? done * 100 / total : 0);
        glyphColor = pal.color(QPalette::Highlight);
        percent = true;
    }
    if (!glyph.isEmpty()) {
        QFont f = opt.font;
        f.setPointSizeF(f.pointSizeF() * (percent ? 1.0 : 1.25));
        f.setBold(true);
        p->setFont(f);
        p->setPen(glyphColor);
        p->drawText(iconRect, Qt::AlignRight | Qt::AlignVCenter, glyph);
    }

    const int left = card.left() + kPad;
    const int fullWidth = card.width() - 2 * kPad;

    QFont nameFont = opt.font;
    nameFont.setBold(true);
    p->setFont(nameFont);
    p->setPen(pal.color(QPalette::Text));
    // 按两行宽度截断，再按任意字符换行，中文长名也能正常显示
    const QString name = QFontMetrics(nameFont).elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, fullWidth * 2 - 12);
    p->drawText(QRect(left, card.top() + UiFont::px(8), fullWidth, UiFont::px(40)), Qt::AlignLeft | Qt::AlignTop | Qt::TextWrapAnywhere, name);

    QFont subFont = opt.font;
    subFont.setPointSizeF(subFont.pointSizeF() * 0.9);
    p->setFont(subFont);
    QColor subColor = pal.color(QPalette::PlaceholderText);
    if (state == State::Done) subColor = kSuccessColor;
    else if (state == State::Failed) subColor = kFailedColor;
    p->setPen(subColor);
    const int subWidth = fullWidth - (glyph.isEmpty() ? 0 : kIconWidth + 4);
    const QString sub = QFontMetrics(subFont).elidedText(index.data(FileTaskModel::StatusTextRole).toString(), Qt::ElideRight, subWidth);
    p->drawText(QRect(left, card.top() + UiFont::px(50), subWidth, UiFont::px(18)), Qt::AlignLeft | Qt::AlignVCenter, sub);

    const QString timing = index.data(FileTaskModel::TimingTextRole).toString();
    if (!timing.isEmpty()) {
        QFont tf = opt.font;
        tf.setPointSizeF(tf.pointSizeF() * 0.85);
        p->setFont(tf);
        p->setPen(pal.color(QPalette::PlaceholderText));
        p->drawText(QRect(left, card.top() + UiFont::px(68), fullWidth, UiFont::px(16)), Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(tf).elidedText(timing, Qt::ElideRight, fullWidth));
    }

    if (state == State::Decoding || state == State::Transcribing || state == State::Downloading
        || state == State::DownloadingModel || state == State::Separating) {
        const QRectF track(left, card.bottom() - UiFont::px(14), fullWidth, 5);
        QPainterPath trackPath;
        trackPath.addRoundedRect(track, 2.5, 2.5);
        QColor trackColor = pal.color(QPalette::Mid);
        trackColor.setAlpha(120);
        p->fillPath(trackPath, trackColor);

        p->setClipPath(trackPath);
        QRectF fill = track;
        if (determinate) {
            const int done = index.data(FileTaskModel::ProgressRole).toInt();
            fill.setWidth(progressTotal > 0 ? track.width() * done / progressTotal : 0);
        } else {
            const double t = (QDateTime::currentMSecsSinceEpoch() % 1200) / 1200.0;
            fill.setWidth(track.width() * 0.3);
            fill.moveLeft(track.left() + track.width() * (-0.3 + 1.3 * t));
        }
        p->fillRect(fill, pal.color(QPalette::Highlight));
    }

    p->restore();
}
