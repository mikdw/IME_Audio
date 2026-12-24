#include "ModelInfoDelegate.h"
#include "ui/models/ModelInfoModel.h"
#include "sherpa/GpuVariant.h"
#include "ui/controls/ThemedIcon.h"
#include "ui/controls/UiFont.h"
#include <QAbstractItemView>
#include <QHash>
#include <QIcon>
#include <QHelpEvent>
#include <QPainter>
#include <QToolTip>

namespace {
constexpr int kRowHeight = 58;
constexpr int kPad = 12;
constexpr int kRadioWidth = 30;
constexpr int kMetricWidth = 104;
constexpr int kFeatureWidth = 96;
// 小分辨率屏幕上窗口会被压窄：行宽低于阈值时收紧指标/特性列，把宽度让给名称列，避免模型名被截成省略号
constexpr int kCompactBelow = 560;
constexpr int kCompactMetricWidth = 80;
constexpr int kCompactFeatureWidth = 88;
constexpr int kBarCount = 5;
constexpr int kTrashIconSize = 18;
const QColor kSuccessColor(46, 160, 67);
const QColor kFailColor(220, 53, 69);
}

ModelInfoDelegate::Columns ModelInfoDelegate::columns(const QRect& row)
{
    Columns c;
    const QRect r = row.adjusted(kPad, 0, -kPad, 0);
    const bool compact = r.width() < UiFont::px(kCompactBelow);
    const int featureW = UiFont::px(compact ? kCompactFeatureWidth : kFeatureWidth);
    const int metricW = UiFont::px(compact ? kCompactMetricWidth : kMetricWidth);
    c.radio = QRect(r.left(), r.top(), kRadioWidth, r.height());
    c.features = QRect(r.right() - featureW + 1, r.top(), featureW, r.height());
    c.speed = QRect(c.features.left() - metricW, r.top(), metricW, r.height());
    c.accuracy = QRect(c.speed.left() - metricW, r.top(), metricW, r.height());
    c.name = QRect(c.radio.right() + 1, r.top(), c.accuracy.left() - c.radio.right() - 9, r.height());
    return c;
}

QRect ModelInfoDelegate::actionRect(const QRect& row)
{
    const QRect f = columns(row).features;
    const int kActionHeight = UiFont::px(24);
    return QRect(f.left(), f.center().y() - kActionHeight / 2, f.width(), kActionHeight);
}

ModelInfoDelegate::Action ModelInfoDelegate::actionAt(const QRect& row, const QPoint& pos,
                                                      ModelDownloadTracker::State state, bool installed)
{
    if (!actionRect(row).contains(pos)) return Action::None;
    switch (state) {
    case ModelDownloadTracker::State::Downloading: return Action::Cancel;
    case ModelDownloadTracker::State::Failed:      return Action::Retry;
    case ModelDownloadTracker::State::Extracting:  break;
    case ModelDownloadTracker::State::None:        return installed ? Action::Uninstall : Action::None;
    }
    return Action::None;
}

int ModelInfoDelegate::slideOffset(int featuresWidth, qreal progress)
{
    return qRound(featuresWidth * qBound<qreal>(0.0, progress, 1.0));
}

QColor ModelInfoDelegate::uninstallIconColor(const QPalette& pal, bool hovered)
{
    if (hovered) return kFailColor;
    QColor c = pal.color(QPalette::Text);
    c.setAlpha(150);
    return c;
}

void ModelInfoDelegate::setSlide(const QPersistentModelIndex& row, qreal progress, bool buttonHovered)
{
    m_slideRow = row;
    m_slideProgress = progress;
    m_buttonHovered = buttonHovered;
}

qreal ModelInfoDelegate::slideProgressOf(const QModelIndex& index) const
{
    return (m_slideRow.isValid() && QModelIndex(m_slideRow) == index) ? m_slideProgress : 0.0;
}

void ModelInfoDelegate::drawBars(QPainter* p, const QRect& area, int level, const QPalette& pal)
{
    constexpr int kBarWidth = 4;
    constexpr int kBarGap = 2;
    constexpr int kMaxHeight = 14;
    const int baseY = area.center().y() + kMaxHeight / 2;
    QColor off = pal.color(QPalette::Mid);
    off.setAlpha(140);
    for (int i = 0; i < kBarCount; ++i) {
        const int h = 4 + (kMaxHeight - 4) * i / (kBarCount - 1);
        const QRectF bar(area.left() + i * (kBarWidth + kBarGap), baseY - h, kBarWidth, h);
        p->setPen(Qt::NoPen);
        p->setBrush(i < level ? pal.color(QPalette::Text) : off);
        p->drawRoundedRect(bar, 1, 1);
    }
}

QSize ModelInfoDelegate::sizeHint(const QStyleOptionViewItem& opt, const QModelIndex&) const
{
    return QSize(opt.rect.width(), UiFont::px(kRowHeight));
}

void ModelInfoDelegate::paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const
{
    const QPalette& pal = opt.palette;
    const bool selected = opt.state & QStyle::State_Selected;
    const bool hovered = opt.state & QStyle::State_MouseOver;

    p->save();
    p->setRenderHint(QPainter::Antialiasing);

    if (selected || hovered) {
        QColor bg = pal.color(QPalette::Highlight);
        bg.setAlpha(selected ? 40 : 16);
        p->fillRect(opt.rect, bg);
    }
    // 最后一行下方就是卡片边框，不再画分隔线
    if (index.row() < index.model()->rowCount() - 1) {
        QColor line = pal.color(QPalette::Text);
        line.setAlpha(28);
        p->setPen(line);
        p->drawLine(opt.rect.bottomLeft(), opt.rect.bottomRight());
    }

    const Columns c = columns(opt.rect);

    const QRectF ring(c.radio.left() + 1, c.radio.center().y() - 8, 16, 16);
    p->setBrush(Qt::NoBrush);
    p->setPen(QPen(selected ? pal.color(QPalette::Highlight) : pal.color(QPalette::Mid), 1.5));
    p->drawEllipse(ring);
    if (selected) {
        p->setPen(Qt::NoPen);
        p->setBrush(pal.color(QPalette::Highlight));
        p->drawEllipse(ring.adjusted(4, 4, -4, -4));
    }

    QFont nameFont = opt.font;
    nameFont.setBold(true);
    p->setFont(nameFont);
    p->setPen(pal.color(QPalette::Text));
    const QRect nameRect(c.name.left(), c.name.top() + UiFont::px(9), c.name.width(), UiFont::px(20));
    p->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                QFontMetrics(nameFont).elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, nameRect.width()));

    const auto dlState = static_cast<ModelDownloadTracker::State>(index.data(ModelInfoModel::DownloadStateRole).toInt());
    const int dlPercent = index.data(ModelInfoModel::DownloadPercentRole).toInt();
    const QString dlText = index.data(ModelInfoModel::DownloadTextRole).toString();

    QFont subFont = opt.font;
    subFont.setPointSizeF(subFont.pointSizeF() * 0.9);
    p->setFont(subFont);
    QString subText = index.data(ModelInfoModel::LanguagesRole).toStringList().join(QStringLiteral(" · "));
    QColor subColor = pal.color(QPalette::PlaceholderText);
    switch (dlState) {
    case ModelDownloadTracker::State::Downloading:
        subText = dlText.isEmpty() ? tr("Starting download...") : dlText;
        subColor = pal.color(QPalette::Highlight);
        break;
    case ModelDownloadTracker::State::Extracting:
        subText = tr("Extracting... %1%").arg(dlPercent);
        subColor = pal.color(QPalette::Highlight);
        break;
    case ModelDownloadTracker::State::Failed:
        subText = tr("Download failed: %1").arg(dlText);
        subColor = kFailColor;
        break;
    case ModelDownloadTracker::State::None:
        break;
    }
    p->setPen(subColor);
    const QRect langRect(c.name.left(), nameRect.bottom() + 2, c.name.width(), UiFont::px(18));
    p->drawText(langRect, Qt::AlignLeft | Qt::AlignVCenter,
                QFontMetrics(subFont).elidedText(subText, Qt::ElideRight, langRect.width()));

    auto drawMetric = [&](const QRect& col, int level, const QString& value) {
        p->setFont(opt.font);
        if (level <= 0) {
            p->setPen(pal.color(QPalette::PlaceholderText));
            p->drawText(col, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("—"));
            return;
        }
        drawBars(p, col, level, pal);
        p->setPen(pal.color(QPalette::Text));
        p->drawText(col.adjusted(kBarCount * 6 + 8, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, value);
    };
    // 两项都显示 1.0~5.0 的评分（一位小数），具体错误率和耗时放在悬停提示里
    drawMetric(c.accuracy, index.data(ModelInfoModel::AccuracyLevelRole).toInt(),
               QString::number(index.data(ModelInfoModel::AccuracyRatingRole).toDouble(), 'f', 1));
    drawMetric(c.speed, index.data(ModelInfoModel::SpeedLevelRole).toInt(),
               QString::number(index.data(ModelInfoModel::SpeedRatingRole).toDouble(), 'f', 1));

    // 有下载任务时，特性那一列换成"取消 / 重试"，行内进度条画在行底边
    if (dlState != ModelDownloadTracker::State::None) {
        const QRect a = actionRect(opt.rect);
        p->setFont(subFont);
        if (dlState == ModelDownloadTracker::State::Downloading) {
            p->setPen(pal.color(QPalette::Highlight));
            p->drawText(a, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("✕ ") + tr("Cancel"));
        } else if (dlState == ModelDownloadTracker::State::Failed) {
            p->setPen(kFailColor);
            p->drawText(a, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("↻ ") + tr("Retry"));
        }
        constexpr int kBarHeight = 3;
        const QRect track(opt.rect.left(), opt.rect.bottom() - kBarHeight + 1, opt.rect.width(), kBarHeight);
        QColor trackColor = pal.color(QPalette::Mid);
        trackColor.setAlpha(60);
        p->setPen(Qt::NoPen);
        p->setBrush(trackColor);
        p->drawRect(track);
        if (dlState == ModelDownloadTracker::State::Failed) {
            p->setBrush(kFailColor);
            p->drawRect(track);
        } else {
            p->setBrush(pal.color(QPalette::Highlight));
            p->drawRect(QRect(track.left(), track.top(), track.width() * qBound(0, dlPercent, 100) / 100, kBarHeight));
        }
        p->restore();
        return;
    }

    QStringList features;
    QList<QColor> dots;
    if (index.data(ModelInfoModel::InstalledRole).toBool()) {
        features << tr("Installed");
        dots << kSuccessColor;
    }
    if (index.data(ModelInfoModel::BuiltinPunctRole).toBool()) {
        features << tr("Punctuation");
        dots << pal.color(QPalette::Highlight);
    }
    const int gpuState = index.data(ModelInfoModel::GpuStateRole).toInt();
    if (gpuState == static_cast<int>(GpuVariant::GpuState::Ready)) {
        features << tr("GPU ready");
        dots << pal.color(QPalette::Highlight);
    } else if (gpuState == static_cast<int>(GpuVariant::GpuState::NotInstalled)) {
        features << tr("GPU not downloaded");
        dots << pal.color(QPalette::Mid);
    } else if (gpuState == static_cast<int>(GpuVariant::GpuState::Unsupported)) {
        features << tr("No GPU support");
        dots << pal.color(QPalette::Mid);
    }
    // 模型自己判断语种：短词、口音下可能串成别的语言，提示用户
    if (index.data(ModelInfoModel::AutoLanguageRole).toBool()) {
        features << tr("Auto language");
        dots << pal.color(QPalette::Mid);
    }
    p->setFont(subFont);
    const bool installed = index.data(ModelInfoModel::InstalledRole).toBool();
    const int slide = installed ? slideOffset(c.features.width(), slideProgressOf(index)) : 0;

    p->save();
    p->setClipRect(c.features);   // 必须先于 translate：裁剪区按设置当下的坐标系计算
    p->translate(-slide, 0);
    // 项多时行高收紧，保证在 58px 的行内放得下
    const int lineH = UiFont::px(features.size() > 3 ? 14 : (features.size() > 2 ? 16 : 18));
    int y = c.features.center().y() - features.size() * lineH / 2;
    for (int i = 0; i < features.size(); ++i, y += lineH) {
        p->setPen(Qt::NoPen);
        p->setBrush(dots[i]);
        p->drawEllipse(QRectF(c.features.left(), y + lineH / 2.0 - 3, 6, 6));
        p->setPen(pal.color(QPalette::Text));
        p->drawText(QRect(c.features.left() + 12, y, c.features.width() - 12, lineH),
                    Qt::AlignLeft | Qt::AlignVCenter, features[i]);
    }
    p->restore();

    if (slide > 0) {
        // 按钮从列的右边界外滑入：滑到头时正好占满整列，和点击判定的 actionRect 一致
        p->save();
        p->setClipRect(c.features);
        const QRect button = actionRect(opt.rect).translated(c.features.width() - slide, 0);
        const bool hot = m_buttonHovered && slide == c.features.width();
        const QColor iconColor = uninstallIconColor(pal, hot);
        if (hot) {
            QColor bg = kFailColor;
            bg.setAlpha(30);
            p->setPen(Qt::NoPen);
            p->setBrush(bg);
            p->drawRoundedRect(button, 6, 6);
        }
        // 图标按颜色缓存：每次 paint 都重新渲染 SVG 会拖慢悬停时的重绘
        static QHash<QRgb, QIcon> cache;
        QIcon& icon = cache[iconColor.rgba()];
        if (icon.isNull()) icon = themedIcon(QStringLiteral("snippet_trash"), iconColor, kTrashIconSize);
        const QPixmap pm = icon.pixmap(kTrashIconSize, kTrashIconSize);
        const QSizeF logical = pm.deviceIndependentSize();
        p->drawPixmap(QPointF(button.center().x() - logical.width() / 2.0 + 0.5,
                              button.center().y() - logical.height() / 2.0 + 0.5), pm);
        p->restore();
    }

    p->restore();
}

bool ModelInfoDelegate::helpEvent(QHelpEvent* e, QAbstractItemView* view, const QStyleOptionViewItem& opt,
                                  const QModelIndex& index)
{
    if (!e || !index.isValid()) return false;
    const Columns c = columns(opt.rect);
    QString tip;
    const auto dlState = static_cast<ModelDownloadTracker::State>(index.data(ModelInfoModel::DownloadStateRole).toInt());
    if (dlState == ModelDownloadTracker::State::Failed) {
        tip = tr("Download failed: %1").arg(index.data(ModelInfoModel::DownloadTextRole).toString());
    } else if (c.accuracy.contains(e->pos()) || c.speed.contains(e->pos())) {
        if (!index.data(ModelInfoModel::BenchmarkedRole).toBool()) {
            tip = tr("Not benchmarked for this language yet");
        } else {
            const double score = index.data(ModelInfoModel::ScoreRole).toDouble();
            const QString metric = index.data(ModelInfoModel::MetricRole).toString().toUpper();
            const double rtf = index.data(ModelInfoModel::RtfRole).toDouble();
            const QVariantList sc = index.data(ModelInfoModel::ScenarioScoresRole).toList();
            const int flags = index.data(ModelInfoModel::BenchmarkFlagsRole).toInt();
            const QString speed = tr("%1 s to transcribe 10 s of speech (CPU)").arg(QString::number(rtf * 10, 'f', 1));
            if (sc.size() == 3) {
                // 综合分 = 长句/短句/噪声等权平均，分项一并列出，才看得出短句或噪声下的短板
                tip = tr("Overall %1 (%2 accuracy)\nLong sentences %3 · Short phrases %4 · Noisy %5\n%6")
                          .arg(QString::number(score, 'f', 1), metric,
                               QString::number(sc[0].toDouble(), 'f', 1),
                               QString::number(sc[1].toDouble(), 'f', 1),
                               QString::number(sc[2].toDouble(), 'f', 1), speed);
                if (flags & 2) tip += tr("\nWeak in at least one scenario");
                if (flags & 1) tip += tr("\nMay output empty or wrong-language text");
            } else {
                tip = tr("%1 error rate %2% · %3")
                          .arg(metric, QString::number(100 - score, 'f', 1), speed);
            }
        }
    } else if (index.data(ModelInfoModel::InstalledRole).toBool() && slideProgressOf(index) >= 1.0
               && actionRect(opt.rect).contains(e->pos())) {
        tip = tr("Uninstall");
    } else if (c.features.contains(e->pos())
               && index.data(ModelInfoModel::GpuStateRole).toInt() == static_cast<int>(GpuVariant::GpuState::NotInstalled)) {
        const double gb = index.data(ModelInfoModel::GpuSizeMbRole).toInt() / 1000.0;
        tip = tr("The GPU version (about %1 GB) is downloaded automatically when GPU mode is switched on").arg(gb, 0, 'f', 1);
    } else {
        tip = index.data(ModelInfoModel::RepoIdRole).toString();
    }
    QToolTip::showText(e->globalPos(), tip, view);
    return true;
}
