#include "LiveTranscriptWidget.h"
#include "ui/delegates/TranscriptLineDelegate.h"
#include "ui/models/TranscriptLineModel.h"
#include "ui/models/TranscriptStore.h"
#include "ui/controls/HoverMenuButton.h"
#include "ui/controls/RevealHandle.h"
#include "ui/controls/TranscriptListView.h"
#include "ui/models/LiveCaptionModel.h"
#include <QPainter>
#include <QTextLayout>
#include <QLineEdit>
#include "ui/controls/ThemedIcon.h"
#include <QAction>
#include <QActionGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QSettings>
#include "ui/controls/AnimatedCheckbox.h"
#include <QClipboard>
#include <QCoreApplication>
#include <QEvent>
#include <QFileInfo>
#include <QFileDialog>
#include <QGuiApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QResizeEvent>
#include <QShowEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QSplitter>
#include "ui/controls/LevelComboBox.h"
#include <QKeyEvent>
#include <QMouseEvent>
#include <QApplication>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include "ui/controls/UiFont.h"
#include <algorithm>

namespace {
constexpr int kLanguageButtonWidth = 140;
constexpr int kLanguageLabelPadding = 24;      // 语言按钮文字两侧的留白
constexpr int kMinLanguageButtonWidth = 100;   // 大字号下顶栏放不下时，语言按钮最窄收到这里
constexpr int kBarSideMargin = 12;   // 顶栏左右留白，按钮不贴窗口边
constexpr int kBarGap = 10;          // 语言胶囊与左右两组按钮之间至少留的间隔
constexpr char kLayoutKey[] = "liveTranscript/layout";
constexpr char kSpeakTranslateKey[] = "liveTranscript/speakTranslate";
// 听对方通道的句子序号和听写的都从 0 开始，进同一个稿子时用最高位分开
constexpr quint64 kListenKeyBit = 1ull << 63;
constexpr int kTailLines = 2;
constexpr int kTailPadding = 6;

// @brief 列表下方固定两行高的“正在说的话”：折行后只画最后两行。
// 高度固定，字多字少都不会推动上面的列表。
class LiveTail : public QLabel
{
public:
    explicit LiveTail(QWidget* parent) : QLabel(parent) { updateHeight(); }
    QSize sizeHint() const override { return QSize(0, height()); }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void changeEvent(QEvent* event) override
    {
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) updateHeight();
        QLabel::changeEvent(event);
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setPen(palette().color(QPalette::Mid));
        p.drawLine(kBarSideMargin, 0, width() - kBarSideMargin, 0);
        // 停止后才处理时一段话可能很长，只排最后一截；起点按整段跳，已经排好的行不会每来一个字就重新折
        const QString all = text();
        const int from = qMax<qsizetype>(0, (all.size() - 600) / 300 * 300);
        QTextLayout layout(all.mid(from), font());
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(option);
        layout.beginLayout();
        int count = 0;
        for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
            line.setLineWidth(width() - 2 * kBarSideMargin);
            line.setPosition(QPointF(0, count++ * fontMetrics().lineSpacing()));
        }
        layout.endLayout();
        // 还没定稿的字比正式的行淡一些
        QColor color = palette().color(QPalette::WindowText);
        color.setAlpha(175);
        p.setPen(color);
        const int first = qMax(0, count - kTailLines);
        const QPointF origin(kBarSideMargin, kTailPadding - first * fontMetrics().lineSpacing());
        for (int i = first; i < count; ++i) layout.lineAt(i).draw(&p, origin);
    }

private:
    void updateHeight() { setFixedHeight(kTailLines * fontMetrics().lineSpacing() + 2 * kTailPadding); }
};
}

LiveTranscriptWidget::LiveTranscriptWidget(QWidget* parent)
    : QWidget(parent)
{
    setupUi();
}

LiveTranscriptWidget::~LiveTranscriptWidget()
{
    flushSave();
}

void LiveTranscriptWidget::setupUi()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 12, 0, 0);
    layout->setSpacing(8);

    auto* bar = new QHBoxLayout;
    m_bar = bar;
    bar->setSpacing(10);
    bar->setContentsMargins(kBarSideMargin, 0, kBarSideMargin, 0);
    m_toggleBtn = new QPushButton(this);
    m_toggleBtn->setCursor(Qt::PointingHandCursor);
    m_injectCheck = new AnimatedCheckBox(this);
    m_injectCheck->setChecked(true);
    m_timestampCheck = new AnimatedCheckBox(this);
    m_autoListenCheck = new AnimatedCheckBox(this);
    m_autoListenCheck->setObjectName(QStringLiteral("live_auto_listen_checkbox"));
    m_layoutCombo = new QComboBox(this);
    m_layoutCombo->setObjectName(QStringLiteral("live_layout_combo"));
    m_layoutCombo->addItem(QString(), QStringLiteral("side"));
    m_layoutCombo->addItem(QString(), QStringLiteral("stacked"));
    m_layoutCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_copyBtn = new HoverMenuButton(this);
    m_copyBtn->setObjectName(QStringLiteral("live_copy_button"));
    m_copyOriginalAction = new QAction(this);
    m_copyTranslationAction = new QAction(this);
    m_copyBtn->addMenuAction(m_copyOriginalAction);
    m_copyBtn->addMenuAction(m_copyTranslationAction);
    m_exportBtn = new QPushButton(this);
    m_clearBtn = new QPushButton(this);
    bar->addWidget(m_toggleBtn);
    bar->addWidget(m_autoListenCheck);
    bar->addWidget(m_timestampCheck);
    m_injectCheck->hide();
    auto* pill = new QFrame(this);
    m_langPill = pill;
    pill->setObjectName(QStringLiteral("lang_pill"));
    pill->setStyleSheet(QStringLiteral(
        "QFrame#lang_pill { border: 1px solid palette(mid); border-radius: 6px; }"
        "QFrame#lang_pill QPushButton { border: none; background: transparent; padding: 0 10px; min-height: 28px; }"
        "QFrame#lang_pill QPushButton:hover { background: rgba(128, 128, 128, 45); }"
        "QFrame#lang_pill QPushButton:pressed { background: rgba(128, 128, 128, 80); }"
        "QFrame#lang_pill QPushButton#lang_source { border-top-left-radius: 5px; border-bottom-left-radius: 5px; }"
        "QFrame#lang_pill QPushButton#lang_target { border-top-right-radius: 5px; border-bottom-right-radius: 5px; }"
        "QFrame#lang_pill QPushButton#lang_swap { background: palette(highlight); border-radius: 0; padding: 0; }"
        "QFrame#lang_pill QPushButton#lang_swap:hover { background: palette(highlight); }"
        "QFrame#lang_pill QPushButton#lang_swap:pressed { background: palette(dark); }"
        "QFrame#lang_pill QPushButton#lang_swap:disabled { background: palette(midlight); }"
        "QFrame#lang_pill QPushButton#lang_target[autoMode=\"true\"] { color: palette(window-text); background: transparent; }"));
    auto* pillLayout = new QHBoxLayout(pill);
    pillLayout->setContentsMargins(0, 0, 0, 0);
    pillLayout->setSpacing(0);
    m_sourceBtn = new QPushButton(pill);
    m_sourceBtn->setObjectName(QStringLiteral("lang_source"));
    m_swapBtn = new QPushButton(pill);
    m_swapBtn->setObjectName(QStringLiteral("lang_swap"));
    m_targetBtn = new QPushButton(pill);
    m_targetBtn->setObjectName(QStringLiteral("lang_target"));
    for (QPushButton* b : { m_sourceBtn, m_swapBtn, m_targetBtn }) {
        b->setFlat(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        pillLayout->addWidget(b);
    }
    m_swapBtn->setIconSize(QSize(18, 18));
    refreshSwapIcon();
    m_sourceBtn->setFixedWidth(kLanguageButtonWidth);
    m_targetBtn->setFixedWidth(kLanguageButtonWidth);
    UiFont::fixWidth(m_swapBtn, 38);
    pill->adjustSize();
    pill->raise();
    connect(m_sourceBtn, &QPushButton::clicked, this, &LiveTranscriptWidget::pickSourceLanguage);
    connect(m_swapBtn, &QPushButton::clicked, this, &LiveTranscriptWidget::swapLanguagesRequested);
    connect(m_targetBtn, &QPushButton::clicked, this, &LiveTranscriptWidget::pickTargetLanguage);
    bar->addStretch();

    // 顶栏：左边管「怎么开始、怎么显示」，中间是语言，右边管「怎么处理结果」；
    // 语言胶囊不在布局里，由 positionLanguagePill 居中并避开两侧按钮，放不下时挪到第二行
    bar->addWidget(m_copyBtn);
    bar->addWidget(m_exportBtn);
    bar->addWidget(m_clearBtn);

    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(0);   // 每句都马上存：等一等再存的话，软件意外退出会丢掉最后几句。0 只是把同一次操作的几个改动合成一次写入
    connect(m_saveTimer, &QTimer::timeout, this, &LiveTranscriptWidget::flushSave);

    m_model = new TranscriptLineModel(this);
    m_list = new TranscriptListView(this);
    m_list->setObjectName(QStringLiteral("live_transcript_list"));
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setSelectionRectVisible(true);   // 从空白处拖出框选，和文件管理器一样
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_list->setMouseTracking(true);
    m_delegate = new TranscriptLineDelegate(m_list);
    m_list->setItemDelegate(m_delegate);
    m_list->setModel(m_model);
    m_list->viewport()->installEventFilter(this);
    // 右键：默认选中被点的行（已在选区内则保留选区），菜单对选区操作
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_list, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        const int row = m_list->indexAt(pos).row();
        if (row < 0) return;
        QMenu menu(this);
        menu.addAction(tr("Edit and Read Aloud"), this, [this, row]() { editThenSpeak(row); });
        menu.addSeparator();
        menu.addAction(tr("Copy Original"), this, &LiveTranscriptWidget::copyOriginal);
        QAction* copyTr = menu.addAction(tr("Copy Translation"), this, &LiveTranscriptWidget::copyTranslation);
        copyTr->setEnabled(m_copyTranslationAction->isEnabled());
        menu.exec(m_list->viewport()->mapToGlobal(pos));
    });

    auto* copyAction = new QAction(m_list);
    copyAction->setShortcut(QKeySequence::Copy);
    copyAction->setShortcutContext(Qt::WidgetShortcut);
    m_list->addAction(copyAction);
    // Ctrl+C 只复制选中行的原文
    connect(copyAction, &QAction::triggered, this, [this]() {
        copySide(false, m_model->linesText(selectedRowList(), withTime()));
    });

    m_placeholder = new QLabel(m_list->viewport());
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);
    m_placeholder->setForegroundRole(QPalette::PlaceholderText);
    auto* placeholderLayout = new QVBoxLayout(m_list->viewport());
    placeholderLayout->addWidget(m_placeholder);

    layout->addLayout(bar);
    m_buttonRow = new QHBoxLayout;
    m_buttonRow->setSpacing(kBarGap);
    m_buttonRow->setContentsMargins(kBarSideMargin, 0, kBarSideMargin, 0);
    m_buttonRow->addStretch();
    layout->addLayout(m_buttonRow);
    m_secondRow = new QHBoxLayout;
    m_secondRow->setSpacing(kBarGap);
    m_secondRow->setContentsMargins(kBarSideMargin, 0, kBarSideMargin, 0);
    m_pillRow = new QWidget(this);
    m_pillRow->hide();
    m_secondRow->addWidget(m_pillRow, 1);
    layout->addLayout(m_secondRow);
    pill->raise();
    layout->addWidget(createPanes(), 1);
    // 放列表下方：顶栏在 820px 宽时已经排满，再加控件会压到语言胶囊
    layout->addWidget(createSpeakPanel());
    auto* footer = new QHBoxLayout;
    footer->setContentsMargins(kBarSideMargin, 0, kBarSideMargin, 8);
    m_speakHandle = new RevealHandle(this);
    m_speakHandle->setObjectName(QStringLiteral("live_speak_handle"));
    connect(m_speakHandle, &QAbstractButton::toggled, this, &LiveTranscriptWidget::setSpeakPanelOpen);
    footer->addWidget(m_speakHandle, 1);
    m_listenCombo = new LevelComboBox(this);
    m_listenCombo->setObjectName(QStringLiteral("live_listen_device_combo"));
    // 窄面板里设备名让位（下拉列表里看全名），宽时最多到设计宽度
    m_listenCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_listenCombo->setMinimumContentsLength(8);
    m_listenCombo->setMaximumWidth(UiFont::px(340));
    connect(m_listenCombo, &QComboBox::activated, this, [this]() { emit listenDeviceChosen(listenDevice()); });
    footer->addWidget(m_listenCombo, 100);
    footer->addWidget(m_layoutCombo);
    layout->addLayout(footer);

    connect(m_toggleBtn, &QPushButton::clicked, this, [this]() {
        if (m_recording) emit stopRequested();
        else emit startRequested();
    });
    connect(m_injectCheck, &QCheckBox::toggled, this, &LiveTranscriptWidget::injectToggled);
    connect(m_timestampCheck, &QCheckBox::toggled, this, [this](bool on) {
        m_delegate->setShowTime(on);
        m_mineDelegate->setShowTime(on);
        m_mineList->doItemsLayout();
        m_list->doItemsLayout();
        m_list->viewport()->update();
        positionLanguagePill();
    });
    connect(m_layoutCombo, &QComboBox::currentIndexChanged, this, [this]() {
        endEdit(true);
        const QString mode = m_layoutCombo->currentData().toString();
        applyLayoutMode();
        if (!m_settingsFile.isEmpty()) QSettings(m_settingsFile, QSettings::IniFormat).setValue(kLayoutKey, mode);
    });
    connect(m_copyBtn, &QPushButton::clicked, this, &LiveTranscriptWidget::copyOriginal);
    connect(m_copyOriginalAction, &QAction::triggered, this, &LiveTranscriptWidget::copyOriginal);
    connect(m_copyTranslationAction, &QAction::triggered, this, &LiveTranscriptWidget::copyTranslation);
    connect(m_list->selectionModel(), &QItemSelectionModel::selectionChanged, this, &LiveTranscriptWidget::updateButtons);
    connect(m_exportBtn, &QPushButton::clicked, this, &LiveTranscriptWidget::exportText);
    connect(m_clearBtn, &QPushButton::clicked, this, &LiveTranscriptWidget::confirmClear);
    for (auto signal : { &QAbstractItemModel::rowsInserted, &QAbstractItemModel::rowsRemoved }) {
        connect(m_model, signal, this, &LiveTranscriptWidget::updateButtons);
        connect(m_model, signal, this, &LiveTranscriptWidget::scheduleSave);
    }
    // 手动改了文字：按钮状态（有没有译文）、自动保存、行高都要跟着更新
    connect(m_model, &QAbstractItemModel::dataChanged, this, &LiveTranscriptWidget::updateButtons);
    connect(m_model, &QAbstractItemModel::dataChanged, this, &LiveTranscriptWidget::scheduleSave);
    // 列表自己已经重排过；晚到的原文可能插在正在编辑的那一行前面，编辑框跟着挪
    connect(m_model, &QAbstractItemModel::dataChanged, this, &LiveTranscriptWidget::placeEditor);
    for (auto signal : { &QAbstractItemModel::rowsInserted, &QAbstractItemModel::rowsRemoved }) {
        connect(m_model, signal, this, &LiveTranscriptWidget::placeEditor);
    }
    connect(m_model, &TranscriptLineModel::voiceStateChanged, this, [this]() { m_list->viewport()->update(); });
    connect(m_mineModel, &TranscriptLineModel::voiceStateChanged, this, [this]() { m_mineList->viewport()->update(); });
    connect(m_model, &QAbstractItemModel::modelReset, this, [this]() { endEdit(false); });
    connect(m_list, &TranscriptListView::scrolledByUser, this, [this]() { endEdit(true); });
    connect(m_model, &QAbstractItemModel::modelReset, this, &LiveTranscriptWidget::updateButtons);
    connect(m_model, &QAbstractItemModel::modelReset, this, &LiveTranscriptWidget::scheduleSave);

    applyLayoutMode();
    retranslateUi();
    updateButtons();

    // 按文字量过的尺寸（复制按钮、语言名省略、胶囊位置、行高）在字号变化后重新算
    connect(UiFont::notifier(), &UiFont::Notifier::changed, this, [this]() {
        updateCopyButtonWidth();
        updateButtons();
        updateLanguageLabels();
        m_listenCombo->setMaximumWidth(UiFont::px(340));
        m_list->doItemsLayout();
        m_mineList->doItemsLayout();
        this->layout()->activate();
        positionLanguagePill();
    });
}

QWidget* LiveTranscriptWidget::createPanes()
{
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    const auto makePane = [splitter](QLabel*& title, QListView* list, QLabel*& tail, const QString& tailName) {
        auto* pane = new QWidget(splitter);
        auto* column = new QVBoxLayout(pane);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(4);
        title = new QLabel(pane);
        title->setAlignment(Qt::AlignCenter);
        title->setForegroundRole(QPalette::PlaceholderText);
        column->addWidget(title);
        column->addWidget(list, 1);
        tail = new LiveTail(pane);
        tail->setObjectName(tailName);
        tail->hide();
        column->addWidget(tail);
        splitter->addWidget(pane);
        return pane;
    };

    m_mineModel = new TranscriptLineModel(this);
    m_mineList = new TranscriptListView;
    m_mineList->setObjectName(QStringLiteral("live_listen_list"));
    m_mineList->setFrameShape(QFrame::NoFrame);
    m_mineList->setSelectionMode(QAbstractItemView::NoSelection);
    m_mineList->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_mineDelegate = new TranscriptLineDelegate(m_mineList);
    m_mineDelegate->setStacked(true);
    m_mineList->setItemDelegate(m_mineDelegate);
    m_mineList->setModel(m_mineModel);
    connect(m_mineModel, &QAbstractItemModel::rowsInserted, this, &LiveTranscriptWidget::updateButtons);
    connect(m_mineModel, &QAbstractItemModel::modelReset, this, &LiveTranscriptWidget::updateButtons);

    m_listPane = makePane(m_listenTitle, m_list, m_listTail, QStringLiteral("live_tail"));
    m_minePane = makePane(m_mineTitle, m_mineList, m_mineTail, QStringLiteral("live_mine_tail"));
    return splitter;
}

void LiveTranscriptWidget::applyLayoutMode()
{
    const bool dual = m_mode == Mode::Dual;
    m_minePane->setVisible(dual);
    m_listenTitle->setVisible(dual);
    if (m_listenCombo) m_listenCombo->setVisible(m_mode != Mode::Single);
    // 双栏时每栏只有一半宽，原文译文再左右分就读不下了
    m_layoutCombo->setVisible(!dual);
    m_delegate->setStacked(dual || m_layoutCombo->currentData().toString() == QLatin1String("stacked"));
    m_list->relayout();
    updateLiveTails();
    positionLanguagePill();
}

void LiveTranscriptWidget::setMode(Mode mode)
{
    if (mode == m_mode) return;
    endEdit(true);
    m_mode = mode;
    applyLayoutMode();
    updateButtons();
}

void LiveTranscriptWidget::setListenDevices(const QStringList& devices, const QString& current)
{
    const QSignalBlocker blocker(m_listenCombo);
    m_listenCombo->clear();
    m_listenCombo->addItem(tr("Choose the other side's audio"), QString());
    for (const QString& d : devices) m_listenCombo->addItem(d, d);
    m_listenCombo->setCurrentIndex(qMax(0, m_listenCombo->findData(current)));
}

QString LiveTranscriptWidget::listenDevice() const
{
    return m_listenCombo->currentData().toString();
}

// 只有双栏时“我说的”才单独一栏；仅收听时页面上只有左栏，听写结果放到别处就看不见了
TranscriptLineModel* LiveTranscriptWidget::dictationModel() const
{
    return m_mode == Mode::Dual ? m_mineModel : m_model;
}

TranscriptLineModel* LiveTranscriptWidget::activeModel() const
{
    return m_model;
}

void LiveTranscriptWidget::setCaptionModels(LiveCaptionModel* dictation, LiveCaptionModel* listen)
{
    m_dictationCaption = dictation;
    m_listenCaption = listen;
    for (LiveCaptionModel* model : { dictation, listen }) {
        if (model) connect(model, &LiveCaptionModel::liveTextChanged, this, &LiveTranscriptWidget::updateLiveTails);
    }
    updateLiveTails();
}

void LiveTranscriptWidget::updateLiveTails()
{
    if (!m_mineTail) return;
    const QString mine = m_dictationCaption ? m_dictationCaption->liveText() : QString();
    const QString theirs = m_listenCaption ? m_listenCaption->liveText() : QString();
    const bool dual = m_mode == Mode::Dual;
    // 单栏时哪条通道在跑就显示哪条（听对方时又按快捷键听写，两条都显示）
    const QString left = dual ? theirs : theirs + LiveCaptionModel::separatorBetween(theirs, mine) + mine;

    // 录音期间一直占着两行，说话的停顿不会让列表忽高忽低
    const auto apply = [this](QLabel* tail, const QString& text) {
        tail->setText(text);
        tail->setVisible(m_recording || !text.isEmpty());
    };
    apply(m_listTail, left);
    apply(m_mineTail, dual ? mine : QString());
}

void LiveTranscriptWidget::appendListenPending(quint64 seq, const QString& sourceText)
{
    m_model->addPending(seq | kListenKeyBit, sourceText, QTime::currentTime());
}

void LiveTranscriptWidget::completeListenPending(quint64 seq, const QString& sourceText, const QString& finalText)
{
    m_listenShownText = finalText;
    m_listenShownValid = true;
    const QString translation = finalText != sourceText ? finalText : QString();
    if (m_model->completePending(seq | kListenKeyBit, sourceText, translation) || sourceText.isEmpty()) return;
    m_model->add(sourceText, QTime::currentTime(), translation);
}

void LiveTranscriptWidget::appendListenResult(const QString& text)
{
    const bool alreadyShown = m_listenShownValid && m_listenShownText == text;
    m_listenShownValid = false;
    m_listenShownText.clear();
    if (!alreadyShown) m_model->add(text, QTime::currentTime());
}

QWidget* LiveTranscriptWidget::createSpeakPanel()
{
    m_speakPanel = new QWidget(this);
    m_speakPanel->setObjectName(QStringLiteral("live_speak_panel"));
    auto* row = new QHBoxLayout(m_speakPanel);
    row->setContentsMargins(kBarSideMargin, 0, kBarSideMargin, 0);
    row->setSpacing(8);
    m_speakEdit = new QLineEdit(m_speakPanel);
    m_speakEdit->setObjectName(QStringLiteral("live_speak_edit"));
    m_speakEdit->setClearButtonEnabled(true);
    m_speakBtn = new QPushButton(m_speakPanel);
    m_speakTargetCombo = new QComboBox(m_speakPanel);
    m_speakTargetCombo->setObjectName(QStringLiteral("live_speak_target"));
    m_speakTargetCombo->addItem(QString(), QString());
    connect(m_speakTargetCombo, &QComboBox::currentIndexChanged, this, &LiveTranscriptWidget::updateSpeakPlaceholder);
    connect(m_speakTargetCombo, &QComboBox::activated, this, [this]() {
        if (m_settingsFile.isEmpty()) return;
        QSettings(m_settingsFile, QSettings::IniFormat).setValue(kSpeakTranslateKey, !m_speakTargetCombo->currentData().toString().isEmpty());
    });
    row->addWidget(m_speakEdit, 1);
    row->addWidget(m_speakTargetCombo);
    row->addWidget(m_speakBtn);
    m_speakPanel->hide();

    connect(m_speakBtn, &QPushButton::clicked, this, &LiveTranscriptWidget::submitSpeakText);
    connect(m_speakEdit, &QLineEdit::returnPressed, this, &LiveTranscriptWidget::submitSpeakText);
    auto* close = new QAction(m_speakEdit);
    close->setShortcut(Qt::Key_Escape);
    close->setShortcutContext(Qt::WidgetShortcut);
    m_speakEdit->addAction(close);
    connect(close, &QAction::triggered, this, [this]() { m_speakHandle->setChecked(false); });
    return m_speakPanel;
}

void LiveTranscriptWidget::setSpeakPanelOpen(bool open)
{
    // 不做高度动画：每一帧都会让上面的列表重新换行排版，看起来就是闪烁抖动
    setUpdatesEnabled(false);
    m_speakPanel->setVisible(open);
    layout()->activate();
    setUpdatesEnabled(true);
    if (open) m_speakEdit->setFocus();
}

void LiveTranscriptWidget::fillSpeakTargets()
{
    const bool translate = m_settingsFile.isEmpty()
        || QSettings(m_settingsFile, QSettings::IniFormat).value(kSpeakTranslateKey, true).toBool();
    {
        // 只译成对方的语言：它就是语言胶囊右边那一项
        const QSignalBlocker blocker(m_speakTargetCombo);
        m_speakTargetCombo->clear();
        for (const LanguageChoice& choice : std::as_const(m_targetChoices)) {
            if (!m_translationEnabled || choice.key != m_targetKey || choice.key == QStringLiteral("不翻译")) continue;
            m_speakTargetCombo->addItem(tr("Translate to %1").arg(choice.text), choice.key);
            break;
        }
        m_speakTargetCombo->addItem(tr("Read as is"), QString());
        m_speakTargetCombo->setCurrentIndex(translate ? 0 : m_speakTargetCombo->count() - 1);
    }
    updateSpeakPlaceholder();
}

void LiveTranscriptWidget::updateSpeakPlaceholder()
{
    m_speakEdit->setPlaceholderText(!m_speakTargetCombo->currentData().toString().isEmpty()
        ? tr("Type in your language, press Enter to translate and read it aloud")
        : tr("Type text in the voice's language, press Enter to read it aloud"));
}

void LiveTranscriptWidget::editThenSpeak(int row)
{
    const QString translation = m_model->translationAt(row);
    m_speakEdit->setText(translation.isEmpty() ? m_model->textAt(row) : translation);
    if (!translation.isEmpty()) m_speakTargetCombo->setCurrentIndex(m_speakTargetCombo->findData(QString()));
    m_speakHandle->setChecked(true);
    m_speakEdit->setFocus();
}

void LiveTranscriptWidget::submitSpeakText()
{
    const QString text = m_speakEdit->text().trimmed();
    if (text.isEmpty()) return;
    emit speakRequested(text, m_speakTargetCombo->currentData().toString());
    m_speakEdit->selectAll();   // 回车可重读，直接打字则覆盖
}

void LiveTranscriptWidget::setSettingsFile(const QString& path)
{
    const QString mode = QSettings(path, QSettings::IniFormat).value(kLayoutKey, QStringLiteral("stacked")).toString();
    m_layoutCombo->setCurrentIndex(qMax(0, m_layoutCombo->findData(mode)));
    m_settingsFile = path;
    fillSpeakTargets();
}

void LiveTranscriptWidget::appendUtterance(const QString& text, const QString& translation, const QDateTime& time)
{
    dictationModel()->add(text, time.time(), translation);
}

void LiveTranscriptWidget::appendPending(quint64 seq, const QString& sourceText, const QString& language)
{
    dictationModel()->addPending(seq, sourceText, QTime::currentTime(), language);
}

void LiveTranscriptWidget::completePending(quint64 seq, const QString& sourceText, const QString& finalText,
                                           const QString& language)
{
    const QString translation = (!finalText.isEmpty() && finalText != sourceText) ? finalText : QString();
    if (dictationModel()->completePending(seq, sourceText, translation)) return;
    // 等译文期间模式变了（单栏与双栏互换），原文那一行在另一个稿子里
    TranscriptLineModel* other = dictationModel() == m_model ? m_mineModel : m_model;
    if (other->completePending(seq, sourceText, translation) || sourceText.isEmpty()) return;
    dictationModel()->add(sourceText, QTime::currentTime(), translation, seq, language);
}

void LiveTranscriptWidget::setVoiceColumnVisible(bool visible)
{
    endEdit(true);
    m_delegate->setShowVoice(visible);
    m_mineDelegate->setShowVoice(visible);
    m_list->doItemsLayout();
    m_list->viewport()->update();
    positionLanguagePill();
}

void LiveTranscriptWidget::setVoiceState(quint64 seq, VoiceState state)
{
    // 朗读期间模式可能变过，这一行不一定在当前模式的稿子里；序号只会在其中一个里找到
    m_model->setVoiceState(seq, state);
    m_mineModel->setVoiceState(seq, state);
}

void LiveTranscriptWidget::setRecording(bool recording)
{
    // 只有“听对方”在录时听写工作流是空闲的，设置锁不会管它，这里一起禁用；
    // 放在提前返回之前：设置锁解开时可能另一条通道还在录
    m_autoListenCheck->setEnabled(!recording && m_autoPair.isEmpty());
    if (m_recording == recording) return;
    m_recording = recording;
    updateButtons();
    updateLiveTails();
}

bool LiveTranscriptWidget::injectToForeground() const
{
    return m_injectCheck->isChecked();
}

void LiveTranscriptWidget::setInjectToForeground(bool on)
{
    m_injectCheck->setChecked(on);
}

bool LiveTranscriptWidget::withTime() const
{
    return m_timestampCheck->isChecked();
}

void LiveTranscriptWidget::updateButtons()
{
    m_toggleBtn->setText(m_recording ? tr("Stop") : tr("Start"));
    const bool has = m_model->rowCount() > 0;
    const int selected = selectedRowList().size();
    // 按钮名只写数量，原文还是译文写在菜单项里；点按钮本身复制原文
    const QString arrow = QStringLiteral(" ▾");
    m_copyBtn->setEnabled(has);
    m_copyBtn->setText((selected > 0 ? tr("Copy (%1)").arg(selected) : tr("Copy")) + arrow);
    m_copyOriginalAction->setText(selected > 0 ? tr("Copy Original (%1)").arg(selected) : tr("Copy Original (All)"));
    // 没开翻译、还没有译文时没有可复制的
    m_copyTranslationAction->setEnabled(has && m_model->hasTranslation());
    m_copyTranslationAction->setText(selected > 0 ? tr("Copy Translation (%1)").arg(selected) : tr("Copy Translation (All)"));
    m_exportBtn->setEnabled(has);
    m_clearBtn->setEnabled(has || (m_mineModel && m_mineModel->rowCount() > 0));
    m_placeholder->setVisible(!has);
}

QList<int> LiveTranscriptWidget::selectedRowList() const
{
    QList<int> rows;
    for (const QModelIndex& idx : m_list->selectionModel()->selectedIndexes()) rows << idx.row();
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    return rows;
}

void LiveTranscriptWidget::copyOriginal()
{
    const QList<int> rows = selectedRowList();
    const QString text = rows.isEmpty() ? m_model->allText(withTime()) : m_model->linesText(rows, withTime());
    copySide(false, text);
}

void LiveTranscriptWidget::copyTranslation()
{
    const QList<int> rows = selectedRowList();
    const QString text = rows.isEmpty() ? m_model->allTranslationText(withTime())
                                        : m_model->translationLinesText(rows, withTime());
    copySide(true, text);
}

// 所有复制入口共用：写剪贴板并发 copied，由宿主弹信息条，让用户知道复制成功了
void LiveTranscriptWidget::copySide(bool translation, const QString& text)
{
    if (text.isEmpty()) return;
    QGuiApplication::clipboard()->setText(text);
    emit copied(translation ? QStringLiteral("已复制译文") : QStringLiteral("已复制原文"));
}

// 原文、译文分成两个文件导出：选一个文件名，原文写到它，译文写到同名加 .translation 的文件；没有译文就只写一个
void LiveTranscriptWidget::exportText()
{
    const QString original = m_model->allText(withTime());
    if (original.isEmpty()) return;
    const QString suggested = QStringLiteral("transcript_%1.txt")
                                  .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmm")));
    const QString path = QFileDialog::getSaveFileName(this, tr("Export Transcript"), suggested,
                                                      tr("Text files (*.txt)"));
    if (path.isEmpty()) return;
    bool ok = TranscriptStore::exportTxt(path, original);
    const QString translation = m_model->allTranslationText(withTime());
    if (ok && !translation.isEmpty()) {
        const QFileInfo info(path);
        const QString translationPath = info.dir().filePath(info.completeBaseName() + QStringLiteral(".translation.")
                                                            + (info.suffix().isEmpty() ? QStringLiteral("txt") : info.suffix()));
        ok = TranscriptStore::exportTxt(translationPath, translation);
    }
    if (!ok) {
        emit errorOccurred(QStringLiteral("导出失败"), QStringLiteral("无法写入所选位置，请换一个文件夹再试"));
    }
}

void LiveTranscriptWidget::setSessionFile(const QString& path)
{
    m_store = std::make_unique<TranscriptStore>(path);

    const QString last = m_store->load();
    if (!last.isEmpty()) {
        m_restoring = true;
        m_model->restore(last);
        m_restoring = false;
    }
    // 窗口销毁不一定发生在退出之前，退出时无论如何补写一次
    connect(qApp, &QCoreApplication::aboutToQuit, this, &LiveTranscriptWidget::flushSave, Qt::UniqueConnection);
}

QString LiveTranscriptWidget::lastLineTime() const
{
    const int rows = m_model->rowCount();
    return rows == 0 ? QString() : m_model->index(rows - 1).data(TranscriptLineModel::TimeRole).toString();
}

void LiveTranscriptWidget::scheduleSave()
{
    if (!m_store || m_restoring) return;
    m_dirty = true;
    if (!m_saveTimer->isActive()) m_saveTimer->start();
}

void LiveTranscriptWidget::flushSave()
{
    if (!m_store || !m_dirty) return;
    m_saveTimer->stop();
    const QString text = m_model->serialize();
    if (text.isEmpty()) {
        m_store->remove();
        m_dirty = false;
        return;
    }
    // 没存成就留着标记，下一句和退出时再试；每句都存，所以只在第一次没存成时提示
    const bool ok = m_store->save(text);
    m_dirty = !ok;
    if (!ok && !std::exchange(m_saveFailed, true)) {
        emit errorOccurred(QStringLiteral("稿子保存失败"),
                           QStringLiteral("无法写入程序数据目录，请检查磁盘空间和目录权限；内容仍在窗口里，可先复制或导出"));
    }
    if (ok) m_saveFailed = false;
}

void LiveTranscriptWidget::confirmClear()
{
    if (QMessageBox::question(this, tr("Clear"), tr("Clear the whole transcript? The saved copy is deleted too."),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
    clearAll();
}

void LiveTranscriptWidget::clearAll()
{
    m_model->clear();
    m_mineModel->clear();
    // 清空是用户明确要抹掉稿子：磁盘上的备份也一并删除，不留隐私内容
    if (m_store) m_store->remove();
    m_dirty = false;
    m_saveTimer->stop();
}

void LiveTranscriptWidget::beginEdit(int row, bool translation)
{
    endEdit(true);
    const QModelIndex idx = m_model->index(row);
    if (!idx.isValid()) return;
    m_list->setHeld(true);
    m_editIndex = idx;
    m_editTranslation = translation;
    m_editor = new QPlainTextEdit(m_list->viewport());
    m_editor->setFrameShape(QFrame::StyledPanel);
    m_editor->setPlainText(translation ? m_model->translationAt(row) : m_model->textAt(row));
    placeEditor();
    m_editor->installEventFilter(this);
    m_editor->show();
    m_editor->setFocus();
    m_editor->selectAll();
}

void LiveTranscriptWidget::placeEditor()
{
    if (!m_editor) return;
    if (!m_editIndex.isValid()) {
        endEdit(false);
        return;
    }
    // 前面插了行，编辑中的行可能被挤出视野
    if (!m_list->viewport()->rect().contains(m_list->visualRect(m_editIndex))) m_list->reveal(m_editIndex);
    // 盖住这一栏；至少两行高，改长句时看得见
    QRect r = m_delegate->sideRect(m_list->visualRect(m_editIndex), m_editTranslation, m_editIndex);
    r.setHeight(qMax(r.height(), m_editor->fontMetrics().lineSpacing() * 2 + 16));
    m_editor->setGeometry(r.adjusted(-2, -4, 2, 4));
}

void LiveTranscriptWidget::endEdit(bool commit)
{
    if (!m_editor) return;
    QPlainTextEdit* editor = m_editor;
    m_editor = nullptr;   // 先清掉，提交引发的失焦不会再进来一次
    // 行没了（稿子清空）就放弃，row() 为 -1 时下面两个写入都不生效
    const int row = m_editIndex.row();
    const bool translation = m_editTranslation;
    m_editIndex = QPersistentModelIndex();
    const QString text = editor->toPlainText();
    editor->removeEventFilter(this);
    editor->deleteLater();
    if (commit && translation) m_model->setTranslation(row, text);
    else if (commit) m_model->setText(row, text);
    m_list->setHeld(false);   // 写回之后才放开：点别处结束编辑时，列表不能在鼠标底下滚走
}

bool LiveTranscriptWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (m_editor && watched == m_editor) {
        if (event->type() == QEvent::KeyPress) {
            auto* ke = static_cast<QKeyEvent*>(event);
            const bool enter = (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
                && !(ke->modifiers() & Qt::ShiftModifier);   // 一句话一行，Enter 直接提交
            if (enter || ke->key() == Qt::Key_Escape) {
                endEdit(enter);
                if (m_list->followsEnd()) m_list->followEnd();
                return true;
            }
        } else if (event->type() == QEvent::FocusOut) {
            endEdit(true);
        }
        return false;
    }
    if (watched != m_list->viewport()) return QWidget::eventFilter(watched, event);
    // 这个事件是从面板的布局过程里发出来的，当场重排页面会嵌套进那次布局，外层接着用旧尺寸摆控件
    // （“正在说的话”会被摆到面板外面），所以排到事件循环里做
    if (event->type() == QEvent::Resize) {
        QMetaObject::invokeMethod(this, &LiveTranscriptWidget::positionLanguagePill, Qt::QueuedConnection);
        if (m_editor) QMetaObject::invokeMethod(this, &LiveTranscriptWidget::placeEditor, Qt::QueuedConnection);
    }
    const auto type = event->type();
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonRelease
        && type != QEvent::MouseButtonDblClick && type != QEvent::MouseMove)
        return QWidget::eventFilter(watched, event);

    auto* me = static_cast<QMouseEvent*>(event);
    const QPoint pos = me->position().toPoint();
    const QModelIndex idx = m_list->indexAt(pos);
    const auto hit = idx.isValid() ? m_delegate->hitTest(m_list->visualRect(idx), pos, idx)
                                   : TranscriptLineDelegate::Hit::None;
    const bool onText = hit == TranscriptLineDelegate::Hit::Original || hit == TranscriptLineDelegate::Hit::Translation;

    if (type == QEvent::MouseMove) {
        return false;
    }

    // 单击、Ctrl / Shift 点击、点空白、框选都交给 QListView 默认处理，行为和文件管理器一致；
    // 只有双击文字才接管：在这一侧原位编辑
    if (type != QEvent::MouseButtonDblClick || !onText || me->button() != Qt::LeftButton) return false;
    beginEdit(idx.row(), hit == TranscriptLineDelegate::Hit::Translation);
    return true;
}

void LiveTranscriptWidget::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange) retranslateUi();
    if ((event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange) && m_swapBtn) refreshSwapIcon();
    QWidget::changeEvent(event);
}

void LiveTranscriptWidget::positionLanguagePill()
{
    if (!m_langPill || !m_list || !m_delegate || !m_pillRow) return;

    // 左边（开始、自动监听、时间戳）加右边（复制、导出、清空）一行都放不下时，时间戳挪到第二行。
    // 展开面板的最小宽度比这一行窄，挤在一起会互相盖住
    const auto widthOf = [this](std::initializer_list<QWidget*> widgets) {
        int total = 0;
        for (QWidget* w : widgets) {
            w->ensurePolished();
            total += qMax(w->sizeHint().width(), w->minimumWidth()) + m_bar->spacing();
        }
        return total;
    };
    const int startSide = 2 * kBarSideMargin + widthOf({ m_toggleBtn, m_autoListenCheck });
    const int resultSide = widthOf({ m_copyBtn, m_exportBtn, m_clearBtn });
    const bool compact = width() < startSide + resultSide + widthOf({ m_timestampCheck });
    // 字体宽的系统上，去掉时间戳也可能排不下
    const bool buttonsDown = compact && width() < startSide + resultSide;
    if (buttonsDown != (m_buttonRow->indexOf(m_copyBtn) >= 0)) {
        for (QWidget* w : std::initializer_list<QWidget*>{ m_copyBtn, m_exportBtn, m_clearBtn }) {
            (buttonsDown ? m_bar : m_buttonRow)->removeWidget(w);
            (buttonsDown ? m_buttonRow : m_bar)->addWidget(w);
        }
        layout()->activate();
    }
    if (compact != (m_secondRow->indexOf(m_timestampCheck) >= 0)) {
        if (compact) {
            m_bar->removeWidget(m_timestampCheck);
            m_secondRow->insertWidget(0, m_timestampCheck);
        } else {
            m_secondRow->removeWidget(m_timestampCheck);
            m_bar->insertWidget(m_bar->indexOf(m_autoListenCheck) + 1, m_timestampCheck);
        }
        layout()->activate();
    }

    // 胶囊夹在两侧按钮之间：尽量在页面正中，撞上就被推开
    const int left = m_timestampCheck->geometry().right() + 1 + kBarGap;
    const int right = compact ? width() - kBarSideMargin : m_copyBtn->geometry().left() - kBarGap;
    const int wide = UiFont::px(kLanguageButtonWidth);
    const int border = 2 * m_langPill->frameWidth();
    const auto pillWidth = [&](int button) { return 2 * button + m_swapBtn->minimumWidth() + border; };
    const auto narrowed = [&](int room) {
        return std::clamp((room - border - m_swapBtn->minimumWidth()) / 2, kMinLanguageButtonWidth, wide);
    };
    // 语言按钮随字号放宽；两侧按钮也变宽了，放不下时先收窄语言按钮
    int buttonWidth = UiFont::scale() > 1.0 ? narrowed(right - left) : wide;
    // 收窄到语言名要被省略时（中文里只剩“对方：…”，看不出是什么语言），宁可另起一行。
    // 名字长到放宽到头也要省略的，另起一行也救不了，照旧原地收窄
    ensurePolished();
    m_sourceBtn->ensurePolished();
    const QFontMetrics fm(m_sourceBtn->font());
    const auto labelWidth = [&](const QString& pattern, const QString& name) {
        return fm.horizontalAdvance(pattern.arg(name) + QStringLiteral(" \u25BE")) + kLanguageLabelPadding;
    };
    const int needed = m_autoPair.isEmpty()
        ? qMax(labelWidth(tr("Me: %1"), m_sourceName), labelWidth(tr("Them: %1"), m_targetName))
        : qMax(labelWidth(QStringLiteral("%1"), autoPairName()),
               labelWidth(QStringLiteral("%1"), tr("\u2192ZH \u00B7 ZH\u2192EN")));
    const int narrowest = needed <= wide ? qMax(needed, kMinLanguageButtonWidth) : kMinLanguageButtonWidth;
    const bool wrapped = compact || pillWidth(UiFont::scale() > 1.0 ? narrowest : wide) > right - left;
    if (wrapped) buttonWidth = narrowed(compact ? right - left : width() - 2 * kBarSideMargin);
    if (buttonWidth != m_sourceBtn->minimumWidth()) {
        m_sourceBtn->setFixedWidth(buttonWidth);
        m_targetBtn->setFixedWidth(buttonWidth);
        updateLanguageLabels();
    }
    m_langPill->layout()->activate();
    m_langPill->adjustSize();
    if (wrapped == m_pillRow->isHidden() || (wrapped && m_pillRow->height() != m_langPill->height())) {
        m_pillRow->setFixedHeight(m_langPill->height());
        m_pillRow->setVisible(wrapped);
        layout()->activate();
    }
    int x = (width() - m_langPill->width()) / 2;
    if (!wrapped || compact) x = std::clamp(x, left, qMax(left, right - m_langPill->width()));
    const int centerY = wrapped ? m_pillRow->geometry().center().y() : m_toggleBtn->geometry().center().y();
    m_langPill->move(x, centerY - m_langPill->height() / 2);
}

void LiveTranscriptWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    positionLanguagePill();
}

void LiveTranscriptWidget::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    positionLanguagePill();
}

void LiveTranscriptWidget::refreshSwapIcon()
{
    const QColor color = m_swapBtn->isEnabled() ? palette().color(QPalette::HighlightedText)
                                                : palette().color(QPalette::Disabled, QPalette::ButtonText);
    m_swapBtn->setIcon(themedIcon(QStringLiteral("lang_swap"), color, 18));
}

void LiveTranscriptWidget::setTranslationEnabled(bool enabled)
{
    const bool changed = m_translationEnabled != enabled;
    m_translationEnabled = enabled;
    applyLanguageControls();
    if (changed) fillSpeakTargets();
}

void LiveTranscriptWidget::setAutoLanguage(const QString& pair)
{
    if (m_autoPair == pair) return;
    m_autoPair = pair;
    applyLanguageControls();
    updateLanguageLabels();
    positionLanguagePill();
}

void LiveTranscriptWidget::setAutoDownloadProgress(int percent)
{
    if (m_autoDownload == percent) return;
    m_autoDownload = percent;
    updateLanguageLabels();
}

QString LiveTranscriptWidget::autoPairName() const
{
    if (m_autoDownload >= 0) return tr("Models %1%").arg(m_autoDownload);
    // 按钮放不下全称，省略掉的会正好是外语名，所以“中文”用短写
    if (m_autoPair == QLatin1String("en")) return tr("ZH + English");
    if (m_autoPair == QLatin1String("tl")) return tr("ZH + Filipino");
    return tr("ZH + Hindi");
}

void LiveTranscriptWidget::applyLanguageControls()
{
    const bool autoMode = !m_autoPair.isEmpty();
    // 自动模式下译向由每句话的语言决定，没有可选的目标语言，也没有可交换的两端
    // 自动模式下右边这个按钮不能点，但写的是译向，要看得清，不能用停用的浅灰色
    if (m_targetBtn->property("autoMode").toBool() != autoMode) {
        m_targetBtn->setProperty("autoMode", autoMode);
        m_targetBtn->style()->unpolish(m_targetBtn);
        m_targetBtn->style()->polish(m_targetBtn);
    }
    m_targetBtn->setEnabled(m_translationEnabled && !autoMode);
    m_swapBtn->setEnabled(m_translationEnabled && !autoMode);
    refreshSwapIcon();
    const QString explain = tr("Automatic language: each sentence is detected on its own. Chinese is translated into English, "
                               "the other language into Chinese. Nothing is typed into other apps");
    m_sourceBtn->setToolTip(autoMode ? explain : tr("The language you speak. What they say is translated into it"));
    m_targetBtn->setToolTip(autoMode ? explain : tr("The language they speak. What you say or type is translated into it"));
    m_swapBtn->setToolTip(tr("Swap my language and their language"));
    // 自动模式总是逐句断句，开关此时不起作用；不改它的勾选状态
    m_autoListenCheck->setEnabled(!autoMode && !m_recording);
    m_autoListenCheck->setToolTip(autoMode
        ? tr("Automatic language mode always works sentence by sentence")
        : tr("On: each sentence is transcribed and translated as soon as you finish it. Off: everything is processed after you stop"));
    m_listenCombo->setToolTip(autoMode
        ? tr("Automatic language mode records this device. If none is chosen, it records the recording device from Settings")
        : tr("Input device that carries the other side's voice"));
}

void LiveTranscriptWidget::setLanguagePair(const QString& source, const QString& target)
{
    m_sourceName = source;
    m_targetName = target;
    updateLanguageLabels();
    positionLanguagePill();  // 语言名变长变短会影响胶囊放在哪一行
}

void LiveTranscriptWidget::updateLanguageLabels()
{
    if (!m_autoPair.isEmpty()) {
        const QFontMetrics fm((m_sourceBtn->ensurePolished(), m_sourceBtn->font()));
        const QString arrow = QStringLiteral(" \u25BE");
        const int room = m_sourceBtn->minimumWidth() - kLanguageLabelPadding;
        m_sourceBtn->setText(fm.elidedText(autoPairName(), Qt::ElideRight, room - fm.horizontalAdvance(arrow)) + arrow);
        m_targetBtn->setText(fm.elidedText(tr("\u2192ZH \u00B7 ZH\u2192EN"), Qt::ElideRight, room));
        return;
    }
    if (m_sourceName.isEmpty() && m_targetName.isEmpty()) return;
    const QString arrow = QStringLiteral(" \u25BE");
    m_sourceBtn->ensurePolished();
    const QFontMetrics fm(m_sourceBtn->font());
    // 只省略语言名，「我 / 对方」要始终看得见
    const auto label = [&](const QString& pattern, const QString& name) {
        const int room = m_sourceBtn->minimumWidth() - kLanguageLabelPadding - fm.horizontalAdvance(pattern.arg(QString()) + arrow);
        return pattern.arg(fm.elidedText(name, Qt::ElideRight, room)) + arrow;
    };
    m_sourceBtn->setText(label(tr("Me: %1"), m_sourceName));
    m_targetBtn->setText(label(tr("Them: %1"), m_targetName));
}

void LiveTranscriptWidget::setSourceChoices(const QList<LanguageChoice>& choices, const QString& currentKey)
{
    m_sourceChoices = choices;
    m_sourceKey = currentKey;
}

void LiveTranscriptWidget::setTargetChoices(const QList<LanguageChoice>& choices, const QString& currentKey)
{
    m_targetChoices = choices;
    m_targetKey = currentKey;
    fillSpeakTargets();
}

QString LiveTranscriptWidget::chooseLanguage(QWidget* anchor, const QList<LanguageChoice>& choices, const QString& currentKey)
{
    if (choices.isEmpty()) return {};
    QMenu menu(this);
    for (const LanguageChoice& c : choices) {
        QAction* a = menu.addAction(c.text);
        a->setData(c.key);
        a->setCheckable(true);
        a->setChecked(c.key == currentKey);
    }
    const QAction* chosen = menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
    return chosen ? chosen->data().toString() : QString();
}

void LiveTranscriptWidget::fillSourceMenu(QMenu& menu)
{
    auto* group = new QActionGroup(&menu);
    const auto add = [&menu, group](const QString& text, bool checked) {
        QAction* a = menu.addAction(text);
        a->setCheckable(true);
        group->addAction(a);
        a->setChecked(checked);
        return a;
    };
    // addSection 的标题在 Fusion 样式下画不出来，用一个不可点的条目当小标题
    menu.addAction(tr("Auto detect"))->setEnabled(false);
    const struct { const char* pair; QString text; } pairs[] = {
        { "en", tr("Chinese + English") },
        { "tl", tr("Chinese + Filipino (English mixed)") },
        { "hi", tr("Chinese + Hindi (English mixed)") },
    };
    for (const auto& p : pairs) {
        const QString pair = QLatin1String(p.pair);
        QAction* a = add(p.text, m_autoPair == pair);
        a->setData(pair);
        connect(a, &QAction::triggered, this, [this, pair]() { emit autoLanguageChosen(pair); });
    }
    menu.addSeparator();
    for (const LanguageChoice& c : std::as_const(m_sourceChoices)) {
        const QString key = c.key;
        QAction* a = add(c.text, m_autoPair.isEmpty() && key == m_sourceKey);
        a->setData(key);
        connect(a, &QAction::triggered, this, [this, key]() { emit sourceLanguageChosen(key); });
    }
}

void LiveTranscriptWidget::pickSourceLanguage()
{
    QMenu menu(this);
    fillSourceMenu(menu);
    menu.exec(m_sourceBtn->mapToGlobal(QPoint(0, m_sourceBtn->height())));
}

void LiveTranscriptWidget::pickTargetLanguage()
{
    const QString key = chooseLanguage(m_targetBtn, m_targetChoices, m_targetKey);
    if (!key.isEmpty()) emit targetLanguageChosen(key);
}

// 选中行数从 1 位变到 3 位，按钮名变长会把右侧按钮推着动，先按最长的名字撑出宽度；
// 之后要调 updateButtons() 把实际文字换回来
void LiveTranscriptWidget::updateCopyButtonWidth()
{
    m_copyBtn->setText(tr("Copy (%1)").arg(999) + QStringLiteral(" ▾"));
    m_copyBtn->setMinimumWidth(0);
    m_copyBtn->setMinimumWidth(m_copyBtn->sizeHint().width());
}

void LiveTranscriptWidget::retranslateUi()
{
    m_injectCheck->setLabelText(tr("Also type into the foreground window"));
    m_injectCheck->setToolTip(tr("Turn off when you are typing yourself, so the transcript only goes here"));
    m_autoListenCheck->setLabelText(tr("Auto listen"));
    m_timestampCheck->setLabelText(tr("Timestamps"));
    m_timestampCheck->setToolTip(tr("Show the time of each line and include it when copying all or exporting"));
    m_speakHandle->setToolTip(tr("Type text to read aloud"));
    fillSpeakTargets();
    m_speakBtn->setText(tr("Read aloud"));
    m_layoutCombo->setItemText(0, tr("Side by side"));
    m_layoutCombo->setItemText(1, tr("Stacked"));
    m_layoutCombo->setToolTip(tr("How the original and the translation of a sentence are arranged"));
    m_copyBtn->setToolTip(tr("Copy the original text of the selected lines, or of all lines when none are selected. Hover for the translation"));
    updateCopyButtonWidth();
    m_listenTitle->setText(tr("They say"));
    m_mineTitle->setText(tr("I say"));
    if (m_listenCombo->count() > 0) m_listenCombo->setItemText(0, tr("Choose the other side's audio"));
    m_exportBtn->setText(tr("Export"));
    m_clearBtn->setText(tr("Clear"));
    m_placeholder->setText(tr("Each sentence appears here on its own line as you speak. Click to select lines (Ctrl/Shift+click for several, drag a box on empty space), double-click a text to edit it, right-click to copy."));
    applyLanguageControls();
    updateLanguageLabels();
    // 语言标签的宽度跟界面语言走，行高要重量
    m_list->doItemsLayout();
    m_mineList->doItemsLayout();
    updateButtons();
}
