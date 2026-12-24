#include <gtest/gtest.h>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFrame>
#include <QGroupBox>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include "config/ConfigManager.h"
#include "services/dictionary/DictionaryProfiles.h"
#include "snippets/SnippetStore.h"
#include "ui/controls/AnimatedCheckbox.h"
#include "ui/controls/BatchImportDialog.h"
#include "ui/controls/ControlBar.h"
#include "ui/controls/GoogleSheetsDialog.h"
#include "ui/controls/HoldRecordingBadge.h"
#include "ui/controls/ShortcutEdit.h"
#include "ui/delegates/FileTaskDelegate.h"
#include "ui/delegates/ModelInfoDelegate.h"
#include "ui/delegates/SnippetTreeDelegate.h"
#include "ui/delegates/TranscriptLineDelegate.h"
#include "ui/models/ModelInfoModel.h"
#include "ui/models/SnippetTreeModel.h"
#include "ui/models/TranscriptLineModel.h"
#include "ui/pages/LiveTranscriptWidget.h"
#include "ui/pages/ModelListWidget.h"
#include "ui/pages/SnippetWidget.h"
#include "ui/pages/TermWidget.h"
#include "font_test_fixture.h"

// 字号放大后各个页面、浮层、列表行要跟着长大，调回来要分毫不差。
// 期望值一律从默认字号下量到的实际尺寸乘倍数得出，不抄代码里的常量。

using uifont_test::UiFontTest;
using uifont_test::metricsAtCurrentSize;

namespace {

int grown(int atBase) { return qRound(atBase * UiFont::scale()); }

void spin(int ms = 0)
{
    QElapsedTimer timer;
    timer.start();
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    } while (timer.elapsed() < ms);
}

// 只发"字号变了"通知，不换应用字体和样式表：否则 Qt 自己的字体变化事件也会触发重排，
// 看不出控件有没有接这个通知
void notifyOnly(int size)
{
    UiFont::setCurrent(QString(), size);
    emit UiFont::notifier()->changed();
    spin();
}

// 设置页等会读写配置文件，指到临时目录，别碰用户自己的
class TempConfig {
public:
    TempConfig() : m_old(ConfigManager::configFilePath())
    {
        ConfigManager::setConfigFilePath(m_dir.filePath(QStringLiteral("test.ini")));
    }
    ~TempConfig() { ConfigManager::setConfigFilePath(m_old); }
private:
    QTemporaryDir m_dir;
    QString m_old;
};

// 画到固定 96 DPI 的图上，磅值换算成像素的结果各平台一致
QImage canvas(const QSize& size)
{
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.setDotsPerMeterX(qRound(96 / 0.0254));
    image.setDotsPerMeterY(qRound(96 / 0.0254));
    image.fill(Qt::white);
    return image;
}

// area 里有墨迹（与白底不同）的水平条带，每条给出上下边
QList<QPair<int, int>> inkBands(const QImage& image, const QRect& area)
{
    QList<QPair<int, int>> bands;
    bool inside = false;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        bool ink = false;
        for (int x = area.left(); x <= area.right() && !ink; ++x) ink = qGray(image.pixel(x, y)) < 200;
        if (ink && !inside) bands.append({ y, y });
        else if (ink) bands.last().second = y;
        inside = ink;
    }
    return bands;
}

QImage paintModelRow(const QStandardItemModel& model, const QSize& size)
{
    QImage image = canvas(size);
    QPainter p(&image);
    QStyleOptionViewItem opt;
    opt.rect = QRect(QPoint(0, 0), size);
    opt.font = QApplication::font();
    opt.font.setPointSizeF(12 * UiFont::scale() * 72 / 96);
    opt.palette.setColor(QPalette::Text, Qt::black);
    opt.palette.setColor(QPalette::PlaceholderText, Qt::black);
    opt.palette.setColor(QPalette::Mid, Qt::black);
    ModelInfoDelegate().paint(&p, opt, model.index(0, 0));
    return image;
}

}  // namespace

// ---- UiFont 本身 ----

// 代码里写死的磅值和主题 QSS 里的磅值必须按同一倍数换算，否则自绘文字和普通控件一大一小
TEST_F(UiFontTest, CodePointSizesFollowTheChosenSizeLikeTheStyleSheet)
{
    for (int size : { kUiFontMinSize, kUiFontBaseSize, kUiFontMaxSize }) {
        UiFont::setCurrent(QString(), size);
        const QString converted = UiFont::styleSheet(QStringLiteral("8.5pt"), {}, size);
        EXPECT_NEAR(UiFont::pt(8.5), converted.chopped(2).toDouble(), 0.001) << size;
    }
    UiFont::setCurrent(QString(), kUiFontBaseSize);
    const qreal base = UiFont::pt(9);
    UiFont::setCurrent(QString(), kUiFontMaxSize);
    EXPECT_NEAR(UiFont::pt(9), base * UiFont::scale(), 0.001);
}

TEST_F(UiFontTest, LocalStyleSheetFontsAreReappliedOnRefresh)
{
    apply(QString(), kUiFontBaseSize);
    QLabel local(QStringLiteral("x"));
    UiFont::setStyleSheet(&local, QStringLiteral("font-size: 9pt;"));
    local.ensurePolished();
    const qreal before = local.font().pointSizeF();

    apply(QString(), kUiFontMaxSize);
    local.ensurePolished();
    EXPECT_NEAR(local.font().pointSizeF(), before * UiFont::scale(), 0.01);
    apply(QString(), kUiFontBaseSize);
    local.ensurePolished();
    EXPECT_DOUBLE_EQ(local.font().pointSizeF(), before);
}

// ---- 模型列表行 ----

// 列宽要随字号放宽，否则大字号下指标和特性互相压住
TEST_F(UiFontTest, ModelRowColumnsWidenWithTheFont)
{
    for (int width : { 900, 480 }) {   // 宽、窄两套列宽
        UiFont::setCurrent(QString(), kUiFontBaseSize);
        const auto base = ModelInfoDelegate::columns(QRect(0, 0, width, UiFont::px(58)));
        const int actionHeight = ModelInfoDelegate::actionRect(QRect(0, 0, width, 58)).height();

        UiFont::setCurrent(QString(), kUiFontMaxSize);
        const QRect row(0, 0, grown(width), grown(58));
        const auto big = ModelInfoDelegate::columns(row);
        EXPECT_EQ(big.accuracy.width(), grown(base.accuracy.width())) << width;
        EXPECT_EQ(big.speed.width(), grown(base.speed.width())) << width;
        EXPECT_EQ(big.features.width(), grown(base.features.width())) << width;
        EXPECT_EQ(ModelInfoDelegate::actionRect(row).height(), grown(actionHeight));
        EXPECT_GE(ModelInfoDelegate::actionRect(row).height(), metricsAtCurrentSize().height());
    }
}

// 画出来看：名称、语言、特性标签各行不叠在一起，行的位置和间距跟着字号等比放大
TEST_F(UiFontTest, ModelRowTextLinesKeepTheirPlacesAtMaxSize)
{
    struct Lines { QList<int> names, features; };   // 每行墨迹的中线
    const auto measure = [](int size) {
        UiFont::setCurrent(QString(), size);
        const QSize rowSize(grown(900), ModelInfoDelegate().sizeHint(QStyleOptionViewItem(), {}).height());
        const auto columns = ModelInfoDelegate::columns(QRect(QPoint(0, 0), rowSize));
        const auto centers = [](const QList<QPair<int, int>>& bands) {
            QList<int> result;
            for (const auto& band : bands) result << (band.first + band.second) / 2;
            return result;
        };

        QStandardItemModel model(1, 1);
        const QModelIndex index = model.index(0, 0);
        model.setData(index, QStringLiteral("Agjy Model"), Qt::DisplayRole);
        model.setData(index, QStringList{ QStringLiteral("Agjy English") }, ModelInfoModel::LanguagesRole);
        Lines lines;
        lines.names = centers(inkBands(paintModelRow(model, rowSize), columns.name));

        // 三项特性：已安装、自带标点、GPU 就绪
        model.setData(index, true, ModelInfoModel::InstalledRole);
        model.setData(index, true, ModelInfoModel::BuiltinPunctRole);
        model.setData(index, 2, ModelInfoModel::GpuStateRole);
        // 跳过左侧的圆点，只看文字
        lines.features = centers(inkBands(paintModelRow(model, rowSize), columns.features.adjusted(12, 0, 0, 0)));
        return lines;
    };
    const Lines base = measure(kUiFontBaseSize);
    const Lines big = measure(kUiFontMaxSize);
    ASSERT_EQ(base.names.size(), 2);
    ASSERT_EQ(base.features.size(), 3);
    ASSERT_EQ(big.names.size(), 2) << "名称与语言两行叠在一起了";
    ASSERT_EQ(big.features.size(), 3) << "特性标签行叠在一起了";
    for (int i = 0; i < 2; ++i) EXPECT_NEAR(big.names[i], grown(base.names[i]), 3) << "名称列第 " << i << " 行";
    EXPECT_NEAR(big.features[1] - big.features[0], grown(base.features[1] - base.features[0]), 2);
    EXPECT_NEAR(big.features[2] - big.features[1], grown(base.features[2] - base.features[1]), 2);
}

// ---- 实时转录 ----

TEST_F(UiFontTest, VoiceColumnHoldsItsLongestLabel)
{
    QListView view;
    TranscriptLineDelegate line(&view);
    line.setShowVoice(true);
    for (int size : { kUiFontBaseSize, kUiFontMaxSize }) {
        UiFont::setCurrent(QString(), size);
        const QRect row(0, 0, 1200, grown(40));
        const int room = row.right() - line.sideRect(row, true, {}).right();
        for (const char* label : { "Synthesizing", "Playing", "Played", "Failed" }) {
            EXPECT_GT(room, metricsAtCurrentSize().horizontalAdvance(QLatin1String(label))) << label << " " << size;
        }
    }
}

// 行高是缓存在视图里的，字号变了不重排，文字就挤在旧的行里
TEST_F(UiFontTest, LiveTranscriptRowsAreLaidOutAgainAfterAFontChange)
{
    apply(QString(), kUiFontBaseSize);
    LiveTranscriptWidget live;
    live.setMode(LiveTranscriptWidget::Mode::Dual);   // 两个列表都显示
    QList<QListView*> lists;
    for (const char* name : { "live_transcript_list", "live_listen_list" }) {
        auto* list = live.findChild<QListView*>(QLatin1String(name));
        ASSERT_TRUE(list) << name;
        auto* model = qobject_cast<TranscriptLineModel*>(list->model());
        ASSERT_TRUE(model) << name;
        model->add(QStringLiteral("hello"));
        model->add(QStringLiteral("world"));
        lists << list;
    }
    live.resize(1400, 600);
    live.show();
    spin(50);
    // visualRect 的高度是现问委托的，永远是新值；上次排版记下的是各行的起点，所以量两行起点之间的距离
    const auto height = [](QListView* list) {
        return list->visualRect(list->model()->index(1, 0)).top() - list->visualRect(list->model()->index(0, 0)).top();
    };
    const auto wanted = [](QListView* list) {
        return list->itemDelegate()->sizeHint(QStyleOptionViewItem(), list->model()->index(0, 0)).height();
    };
    // 把列表尺寸钉住：否则顶栏长高会顺带缩小列表、触发重排，看不出收到通知后有没有主动重排
    for (QListView* list : lists) list->setFixedSize(list->size());
    spin(50);
    QList<int> before;
    for (QListView* list : lists) before << height(list);

    notifyOnly(kUiFontMaxSize);
    for (int i = 0; i < lists.size(); ++i) {
        ASSERT_GT(wanted(lists[i]), before[i]) << "行高本该变大，否则这个测试量不出有没有重排";
        EXPECT_EQ(height(lists[i]), wanted(lists[i])) << lists[i]->objectName().toStdString();
    }
    notifyOnly(kUiFontBaseSize);
    for (int i = 0; i < lists.size(); ++i) EXPECT_EQ(height(lists[i]), before[i]);
}

TEST_F(UiFontTest, LiveTranscriptSwapButtonAndDeviceComboWiden)
{
    apply(QString(), kUiFontBaseSize);
    LiveTranscriptWidget live;
    auto* swap = live.findChild<QPushButton*>(QStringLiteral("lang_swap"));
    auto* combo = live.findChild<QComboBox*>(QStringLiteral("live_listen_device_combo"));
    ASSERT_TRUE(swap && combo);
    const int swapBefore = swap->minimumWidth();
    const int comboBefore = combo->maximumWidth();   // 窄面板里它要让位，所以只有上限

    apply(QString(), kUiFontMaxSize);
    EXPECT_EQ(swap->minimumWidth(), grown(swapBefore));
    EXPECT_EQ(swap->maximumWidth(), grown(swapBefore));
    EXPECT_EQ(combo->maximumWidth(), grown(comboBefore));
    apply(QString(), kUiFontBaseSize);
    EXPECT_EQ(swap->maximumWidth(), swapBefore);
    EXPECT_EQ(combo->maximumWidth(), comboBefore);
}

// 大字号下窗口窄时语言按钮要让出位置：只要两侧按钮之间还放得下窄按钮，胶囊就不能盖住它们
TEST_F(UiFontTest, LanguagePillNeverCoversItsNeighboursWhileThereIsRoom)
{
    apply(QString(), kUiFontBaseSize);
    LiveTranscriptWidget live;
    const int baseButton = live.findChild<QPushButton*>(QStringLiteral("lang_source"))->minimumWidth();   // 默认宽度
    apply(QString(), kUiFontMaxSize);
    live.setLanguagePair(QStringLiteral("Chinese"), QStringLiteral("English"));
    auto* source = live.findChild<QPushButton*>(QStringLiteral("lang_source"));
    auto* swap = live.findChild<QPushButton*>(QStringLiteral("lang_swap"));
    auto* copy = live.findChild<QPushButton*>(QStringLiteral("live_copy_button"));
    ASSERT_TRUE(source && swap && copy);
    QWidget* pill = source->parentWidget();
    live.show();

    int narrowRoomChecks = 0;
    for (int width = 1800; width > 400; width -= 4) {
        live.resize(width, 600);
        spin();
        QWidget* timestamps = nullptr;
        for (auto* box : live.findChildren<AnimatedCheckBox*>(Qt::FindDirectChildrenOnly))
            if (!box->isHidden()) timestamps = box;
        ASSERT_TRUE(timestamps);
        // 每个语言按钮能分到的宽度：两侧按钮之间的空隙（各留 10）减去交换按钮，再对半分
        const int room = (copy->geometry().left() - timestamps->geometry().right() - 20 - swap->width()) / 2;
        if (room < 105) continue;   // 再窄就连最窄的按钮也放不下了
        if (room < grown(baseButton) - 5) ++narrowRoomChecks;   // 放不下宽按钮的那一段
        EXPECT_FALSE(pill->geometry().intersects(copy->geometry())) << "width " << live.width() << " room " << room;
        EXPECT_FALSE(pill->geometry().intersects(timestamps->geometry())) << "width " << live.width();
    }
    EXPECT_GT(narrowRoomChecks, 0) << "窗口缩不到需要收窄按钮的宽度，这个测试没有测到东西";
}

// ---- 快捷键输入框 ----

// 键帽的框和加号要跟着字一起变大
TEST_F(UiFontTest, ShortcutKeyCapsGrowWithTheFont)
{
    qApp->setStyleSheet(QString());
    ShortcutEdit edit;
    QPalette pal = edit.palette();
    pal.setColor(QPalette::Midlight, Qt::magenta);   // 键帽底色，量它的高度
    edit.setPalette(pal);
    edit.setShortCut(QStringLiteral("Ctrl+I"));

    const auto capHeight = [&edit]() {
        edit.resize(UiFont::px(600), UiFont::px(30));
        QImage image = canvas(edit.size());
        edit.render(&image);
        int top = -1, bottom = -1;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QColor c = image.pixelColor(x, y);
                if (c.red() > 230 && c.blue() > 230 && c.green() < 40) {
                    if (top < 0) top = y;
                    bottom = y;
                    break;
                }
            }
        }
        return top < 0 ? 0 : bottom - top + 1;
    };
    // 单个窄字母的键帽是正方形，宽度只取决于键帽边长和加号宽度
    edit.resize(UiFont::px(600), UiFont::px(30));
    const auto capsWidth = [&edit]() {
        ShortcutEdit::CaptionLayout layout = edit.captionLayout();
        layout.captions = { QStringLiteral("I"), QStringLiteral("I") };
        return edit.captionsWidth(layout);
    };
    UiFont::refresh();
    const int widthBefore = capsWidth();
    const int capBefore = capHeight();
    ASSERT_GT(capBefore, 10);

    UiFont::setCurrent(QString(), kUiFontMaxSize);
    UiFont::refresh();
    EXPECT_NEAR(capHeight(), grown(capBefore), 2);
    EXPECT_EQ(capsWidth(), grown(widthBefore));
}

TEST_F(UiFontTest, ShortcutEditIsRelaidOutAndRepaintedAfterAFontChange)
{
    apply(QString(), kUiFontBaseSize);
    QWidget host;
    auto* layout = new QVBoxLayout(&host);
    auto* edit = new ShortcutEdit;
    layout->addWidget(edit);
    layout->addStretch();
    host.resize(800, 400);
    host.show();
    spin(50);
    const int before = edit->height();

    struct PaintCounter : QObject {
        int count = 0;
        bool eventFilter(QObject*, QEvent* e) override
        {
            if (e->type() == QEvent::Paint) ++count;
            return false;
        }
    } paints;
    edit->installEventFilter(&paints);
    notifyOnly(kUiFontMaxSize);
    spin(50);
    EXPECT_EQ(edit->height(), grown(before));
    EXPECT_GT(paints.count, 0);
    notifyOnly(kUiFontBaseSize);
    spin(50);
    EXPECT_EQ(edit->height(), before);
}

// ---- 词典页 ----

TEST_F(UiFontTest, DictionaryPageSizesGrowAndReturn)
{
    apply(QString(), kUiFontBaseSize);
    QTemporaryDir dir;
    DictionaryProfiles profiles(dir.filePath("dictionaries"), dir.filePath("terms.tsv"));
    TermWidget widget;
    widget.setDictionaryProfiles(&profiles);
    widget.resize(1600, 700);
    widget.show();
    spin(50);

    auto* profileList = widget.findChild<QListView*>(QStringLiteral("dict_profile_list"));
    auto* tabs = widget.findChild<QFrame*>(QStringLiteral("dict_kind_tabs"));
    ASSERT_TRUE(profileList && tabs);
    QWidget* side = profileList->parentWidget();
    const auto newButtons = side->findChildren<QPushButton*>(Qt::FindDirectChildrenOnly);
    ASSERT_EQ(newButtons.size(), 1);
    QPushButton* newButton = newButtons.first();
    QLabel* arrow = nullptr;
    for (QLabel* label : widget.findChildren<QLabel*>())
        if (label->text() == QStringLiteral("→")) arrow = label;
    ASSERT_TRUE(arrow);

    const auto sizes = [&]() { return QList<int>{ side->width(), tabs->height(), newButton->height(), arrow->width() }; };
    const QList<int> before = sizes();

    apply(QString(), kUiFontMaxSize);
    spin(50);
    const QList<int> big = sizes();
    for (int i = 0; i < before.size(); ++i) EXPECT_EQ(big[i], grown(before[i])) << i;
    EXPECT_GE(newButton->height(), newButton->fontMetrics().height());
    // 分段按钮要填满外框，否则选中底色只有中间一截
    for (QPushButton* tab : tabs->findChildren<QPushButton*>()) EXPECT_GE(tab->height(), tabs->height() - 2);

    apply(QString(), kUiFontBaseSize);
    spin(50);
    EXPECT_EQ(sizes(), before);
}

// 侧栏变宽或窗口变窄后，词条行要跟着视口收窄，不然右端的内容被挡住
TEST_F(UiFontTest, DictionaryRowsFollowTheViewportWidth)
{
    apply(QString(), kUiFontBaseSize);
    QTemporaryDir dir;
    DictionaryProfiles profiles(dir.filePath("dictionaries"), dir.filePath("terms.tsv"));
    for (int i = 0; i < 5; ++i) {
        TermItem item;
        item.wrong = QStringLiteral("w%1").arg(i);
        item.correct = QStringLiteral("c%1").arg(i);
        profiles.library(DictionaryProfiles::defaultId())->addItem(item);
    }
    TermWidget widget;
    widget.setDictionaryProfiles(&profiles);
    widget.resize(2000, 700);
    widget.show();
    spin(50);
    auto* list = widget.findChild<QListView*>(QStringLiteral("terms_list"));
    ASSERT_TRUE(list && list->model()->rowCount() == 5);
    const auto rowWidth = [list]() { return list->visualRect(list->model()->index(0, 0)).width(); };
    const int viewportBefore = list->viewport()->width();
    ASSERT_LE(rowWidth(), viewportBefore);

    apply(QString(), kUiFontMaxSize);
    spin(100);
    ASSERT_LT(list->viewport()->width(), viewportBefore);
    EXPECT_LE(rowWidth(), list->viewport()->width()) << "字号放大后行仍是旧宽度";

    const int viewportLarge = list->viewport()->width();
    widget.resize(widget.width() - 300, 700);
    spin(100);
    ASSERT_LT(list->viewport()->width(), viewportLarge);
    EXPECT_LE(rowWidth(), list->viewport()->width()) << "窗口变窄后行仍是旧宽度";
}

// 词条多到出现竖滚动条时，视口变窄了，每行也要跟着变窄
TEST_F(UiFontTest, DictionaryRowsMakeRoomForTheScrollBar)
{
    apply(QString(), kUiFontBaseSize);
    QTemporaryDir dir;
    DictionaryProfiles profiles(dir.filePath("dictionaries"), dir.filePath("terms.tsv"));
    TermWidget widget;
    widget.setDictionaryProfiles(&profiles);
    widget.resize(1000, 500);
    widget.show();
    spin(50);
    auto* list = widget.findChild<QListView*>(QStringLiteral("terms_list"));
    ASSERT_TRUE(list);
    const int before = list->viewport()->width();
    for (int i = 0; i < 40; ++i) {
        TermItem item;
        item.wrong = QStringLiteral("w%1").arg(i);
        item.correct = QStringLiteral("c%1").arg(i);
        profiles.library(DictionaryProfiles::defaultId())->addItem(item);
    }
    spin(200);
    ASSERT_LT(list->viewport()->width(), before) << "没有出现竖滚动条，这个测试没有测到东西";
    EXPECT_LE(list->visualRect(list->model()->index(0, 0)).width(), list->viewport()->width());
}

// 页面在主窗口和横条面板之间搬动时控件会重新抛光，主题里的 min-height 不能把固定高度盖掉
TEST_F(UiFontTest, FixedHeightSurvivesMovingToAnotherWindow)
{
    apply(QString(), kUiFontMaxSize);
    QWidget first, second;
    auto* page = new QWidget(&first);
    auto* button = new QPushButton(QStringLiteral("x"), page);
    UiFont::fixHeight(button, 30);
    first.show();
    spin();
    UiFont::refresh();
    ASSERT_EQ(button->height(), UiFont::px(30));
    page->setParent(&second);
    page->show();
    second.show();
    spin(20);
    EXPECT_EQ(button->minimumHeight(), UiFont::px(30));
    EXPECT_EQ(button->height(), UiFont::px(30));
}

// ---- 横条、录音浮标、批量导入 ----

TEST_F(UiFontTest, ControlBarTimerWidensAndTheBarStaysOnScreen)
{
    TempConfig config;
    apply(QString(), kUiFontBaseSize);
    ControlBar bar;
    const auto labels = bar.findChildren<QLabel*>(Qt::FindDirectChildrenOnly);
    ASSERT_EQ(labels.size(), 1);
    QLabel* timer = labels.first();
    const int minimumBefore = timer->minimumWidth();

    const QRect screen = QGuiApplication::primaryScreen()->availableGeometry();
    bar.showAt(screen.topLeft() + QPoint(100, 100));
    spin(50);
    bar.move(screen.right() - bar.width() + 1, screen.top() + 100);   // 贴着右边
    const int widthBefore = bar.width();

    apply(QString(), kUiFontMaxSize);
    spin(50);
    EXPECT_EQ(timer->minimumWidth(), grown(minimumBefore));
    ASSERT_GT(bar.width(), widthBefore);
    ASSERT_LE(bar.width(), screen.width()) << "测试屏幕放不下横条";
    EXPECT_LE(bar.geometry().right(), screen.right());

    apply(QString(), kUiFontBaseSize);
    EXPECT_EQ(timer->minimumWidth(), minimumBefore);
}

TEST_F(UiFontTest, HoldRecordingBadgeGrowsWithTheFont)
{
    apply(QString(), kUiFontBaseSize);
    HoldRecordingBadge badge;
    // 胶囊底色不透明、投影很淡：按透明度量胶囊本身的高和宽
    const auto pill = [&badge]() {
        badge.begin(QPoint(400, 400));
        spin(350);   // 等淡入结束
        QImage image = canvas(badge.size());
        image.fill(Qt::transparent);
        badge.render(&image, QPoint(), QRegion(), QWidget::RenderFlags());
        QRect box;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                if (qAlpha(image.pixel(x, y)) > 150) box |= QRect(x, y, 1, 1);
        return box.size();
    };
    const QSize sizeBefore = badge.size();
    const QSize pillBefore = pill();
    ASSERT_GT(pillBefore.height(), 10);

    apply(QString(), kUiFontMaxSize);
    EXPECT_EQ(badge.size(), QSize(grown(sizeBefore.width()), grown(sizeBefore.height())));
    const QSize big = pill();
    EXPECT_NEAR(big.height(), grown(pillBefore.height()), 3);
    // 胶囊宽度跟着文字走（两侧留白不缩放），文字没放大的话宽度不会变
    EXPECT_GT(big.width(), pillBefore.width() * ((UiFont::scale() + 1) / 2));
    EXPECT_LT(big.width(), badge.width());

    apply(QString(), kUiFontBaseSize);
    EXPECT_EQ(badge.size(), sizeBefore);
    badge.hide();
}

TEST_F(UiFontTest, BatchImportDialogControlsGrowWithTheFont)
{
    const auto measure = [](int size) {
        apply(QString(), size);
        BatchImportDialog dialog(false, QStringLiteral("en"), QStringLiteral("zh"));
        auto* help = dialog.findChild<QToolButton*>();
        int issues = 0;
        for (auto* edit : dialog.findChildren<QPlainTextEdit*>())
            if (edit->isReadOnly()) issues = edit->maximumHeight();
        EXPECT_TRUE(help);
        // 圆形按钮：圆角是边长的一半
        EXPECT_TRUE(help->styleSheet().contains(QStringLiteral("border-radius: %1px").arg(help->width() / 2))) << size;
        return QList<int>{ help->width(), help->height(), issues };
    };
    const QList<int> before = measure(kUiFontBaseSize);
    const QList<int> big = measure(kUiFontMaxSize);
    for (int i = 0; i < before.size(); ++i) EXPECT_EQ(big[i], grown(before[i])) << i;

    // 窗口开着时切换字号，圆按钮也要跟着变
    apply(QString(), kUiFontBaseSize);
    BatchImportDialog open(false, QStringLiteral("en"), QStringLiteral("zh"));
    apply(QString(), kUiFontMaxSize);
    EXPECT_EQ(open.findChild<QToolButton*>()->width(), grown(before[0]));
}

// ---- 文件任务卡片、话术树、模型列表、话术页、表格导入 ----

TEST_F(UiFontTest, FileTaskTileGrowsAndHoldsItsLines)
{
    FileTaskDelegate delegate;
    const QSize before = delegate.sizeHint({}, {});
    UiFont::setCurrent(QString(), kUiFontMaxSize);
    const QSize big = delegate.sizeHint({}, {});
    EXPECT_EQ(big, QSize(grown(before.width()), grown(before.height())));
    // 文件名两行、状态一行、耗时一行
    EXPECT_GE(big.height(), metricsAtCurrentSize(true).height() * 2 + metricsAtCurrentSize().height() * 2);
    UiFont::setCurrent(QString(), kUiFontBaseSize);
    EXPECT_EQ(delegate.sizeHint({}, {}), before);
}

TEST_F(UiFontTest, SnippetTreeRowsAndClickTargetsGrow)
{
    QTemporaryDir dir;
    SnippetStore store(dir.filePath(QStringLiteral("data/snippets.json")));
    FolderNode* folder = store.addFolder(QString(), QStringLiteral("Table"));
    ASSERT_TRUE(folder);
    SnippetItem data;
    data.title = QStringLiteral("t");
    data.text = QStringLiteral("x");
    ASSERT_TRUE(store.addItem(folder->id, data));
    store.settings().multilineEnabled = false;

    SnippetTreeModel model(&store);
    const QModelIndex folderIndex = model.index(0, 0);
    const QModelIndex itemIndex = model.index(0, 0, folderIndex);
    ASSERT_TRUE(itemIndex.isValid());
    SnippetTreeDelegate delegate(&store);

    struct Measured { int folder, item, image, keyword; };
    const auto measure = [&]() {
        QStyleOptionViewItem option;
        option.font = QApplication::font();
        option.font.setPixelSize(qRound(12 * UiFont::scale()));
        option.rect = QRect(0, 0, 1000, 0);
        Measured m{};
        m.folder = delegate.sizeHint(option, folderIndex).height();
        m.item = delegate.sizeHint(option, itemIndex).height();
        option.rect.setHeight(m.item);
        for (int x = 0; x < option.rect.width(); ++x) {
            const auto zone = delegate.zoneAt(option, itemIndex, QPoint(x, m.item / 2));
            if (zone == SnippetTreeDelegate::Zone::Image) ++m.image;
            if (zone == SnippetTreeDelegate::Zone::Keyword) ++m.keyword;
        }
        return m;
    };
    const Measured before = measure();
    UiFont::setCurrent(QString(), kUiFontMaxSize);
    const Measured big = measure();
    EXPECT_EQ(big.folder, grown(before.folder));
    EXPECT_EQ(big.item, grown(before.item));
    EXPECT_GE(big.item, metricsAtCurrentSize(true).height());
    // 点击区左右各多出 4 像素固定的容差，不随字号变，先扣掉再比
    constexpr int kSlack = 8;
    EXPECT_NEAR(big.image - kSlack, grown(before.image - kSlack), 1);
    EXPECT_NEAR(big.keyword - kSlack, grown(before.keyword - kSlack), 1);
}

// 模型列表按内容定高，行高变了总高要重新量，否则最后几行看不见
TEST_F(UiFontTest, ModelListHeightFollowsItsRows)
{
    apply(QString(), kUiFontBaseSize);
    ModelListWidget widget;
    widget.setLanguage(QStringLiteral("en"));
    widget.resize(900, widget.sizeHint().height());
    widget.show();
    spin(50);
    auto* list = widget.findChild<QListView*>();
    ASSERT_TRUE(list && list->model()->rowCount() == 3);
    QWidget* header = widget.layout()->itemAt(0)->widget();
    const int headerBefore = header->height();
    const int listBefore = list->minimumHeight();
    const int rowBefore = list->visualRect(list->model()->index(0, 0)).height();

    notifyOnly(kUiFontMaxSize);
    EXPECT_EQ(list->visualRect(list->model()->index(0, 0)).height(), grown(rowBefore));
    EXPECT_GE(list->minimumHeight(), 3 * grown(rowBefore));
    notifyOnly(kUiFontBaseSize);
    EXPECT_EQ(list->minimumHeight(), listBefore);

    apply(QString(), kUiFontMaxSize);
    EXPECT_EQ(header->height(), grown(headerBefore));
}

TEST_F(UiFontTest, SnippetPageToolbarGrowsAndReturns)
{
    apply(QString(), kUiFontBaseSize);
    SnippetWidget widget;
    widget.resize(1600, 700);
    widget.show();
    spin(50);
    const auto searches = widget.findChildren<QLineEdit*>(Qt::FindDirectChildrenOnly);
    ASSERT_EQ(searches.size(), 1);
    QLineEdit* search = searches.first();
    const auto groups = widget.findChildren<QFrame*>(QStringLiteral("snippet_group"));
    ASSERT_EQ(groups.size(), 2);
    QPushButton* icon = groups.first()->findChild<QPushButton*>();
    const auto sizes = [&]() {
        return QList<int>{ search->minimumWidth(), search->height(), groups[0]->height(), groups[1]->height(),
                           icon->width(), icon->height() };
    };
    const QList<int> before = sizes();

    apply(QString(), kUiFontMaxSize);
    spin(50);
    const QList<int> big = sizes();
    for (int i = 0; i < before.size(); ++i) EXPECT_EQ(big[i], grown(before[i])) << i;
    EXPECT_LE(icon->height(), groups.first()->height());
    apply(QString(), kUiFontBaseSize);
    spin(50);
    EXPECT_EQ(sizes(), before);
}

TEST_F(UiFontTest, GoogleSheetsDialogColumnsAndTwoLineItemsGrow)
{
    QTemporaryDir dir;
    SnippetStore store(dir.filePath(QStringLiteral("data/snippets.json")));
    SnippetStore::GoogleSheetConfig sheet;
    sheet.treeId = QStringLiteral("t");
    sheet.title = QStringLiteral("Prices");
    sheet.lastSync = QStringLiteral("2026-01-02 03:04");
    store.addGoogleSheet(sheet);

    const auto measure = [&store](int size) {
        apply(QString(), size);
        GoogleSheetsDialog dialog(&store);
        dialog.show();
        spin(50);
        QList<int> widths;
        for (auto* box : dialog.findChildren<QGroupBox*>())
            if (box->minimumWidth() == box->maximumWidth()) widths << box->width();
        for (auto* edit : dialog.findChildren<QLineEdit*>())
            if (edit->minimumWidth() == edit->maximumWidth()) widths << edit->width();
        EXPECT_EQ(widths.size(), 2) << size;
        QListWidget* saved = nullptr;
        for (auto* list : dialog.findChildren<QListWidget*>())
            if (list->count() == 1) saved = list;
        EXPECT_TRUE(saved);
        // 两行字（名称、上次同步）都要露出来
        if (saved) EXPECT_GE(saved->visualItemRect(saved->item(0)).height(), saved->fontMetrics().lineSpacing() * 2) << size;
        return widths;
    };
    const QList<int> before = measure(kUiFontBaseSize);
    const QList<int> big = measure(kUiFontMaxSize);
    ASSERT_EQ(before.size(), big.size());
    for (int i = 0; i < before.size(); ++i) EXPECT_EQ(big[i], grown(before[i])) << i;
}

// 大字号下内容比设计的最小尺寸还宽：缩到最小时左右两栏不能叠在一起，长标题也不能让列表横向滚动
TEST_F(UiFontTest, GoogleSheetsDialogNeverOverlapsAtItsMinimumSize)
{
    QTemporaryDir dir;
    SnippetStore store(dir.filePath(QStringLiteral("data/snippets.json")));
    SnippetStore::GoogleSheetConfig sheet;
    sheet.treeId = QStringLiteral("t");
    sheet.title = QStringLiteral("A very long spreadsheet title that does not fit ").repeated(4);
    sheet.lastSync = QStringLiteral("2026-12-24 10:00");
    store.addGoogleSheet(sheet);
    for (int size : { kUiFontBaseSize, kUiFontMaxSize }) {
        apply(QString(), size);
        GoogleSheetsDialog dialog(&store);
        dialog.show();
        spin(20);
        dialog.resize(1, 1);
        spin(20);
        EXPECT_GE(dialog.width(), 880);
        const auto boxes = dialog.findChildren<QGroupBox*>(Qt::FindDirectChildrenOnly);
        ASSERT_GE(boxes.size(), 3);
        for (int i = 0; i < boxes.size(); ++i) {
            EXPECT_TRUE(dialog.rect().contains(boxes[i]->geometry())) << size;
            for (int j = i + 1; j < boxes.size(); ++j)
                EXPECT_FALSE(boxes[i]->geometry().intersects(boxes[j]->geometry())) << size << ": " << i << " and " << j;
        }
        for (auto* list : dialog.findChildren<QListWidget*>())
            EXPECT_EQ(list->horizontalScrollBar()->maximum(), 0) << size;
    }
}
