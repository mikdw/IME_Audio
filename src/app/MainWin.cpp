#include "MainWin.h"
#include "ui_MainWin.h"
#include "ui/controls/AudioPresetWidget.h"

#include <QMediaDevices>
#include <QAudioDevice>
#include <QMenu>
#include <QPointer>
#include <QToolButton>
#include <QClipboard>
#include <algorithm>
#include <QDebug>
#include <QLocale>
#include <QSet>
#include <QStandardItemModel>
#include <QDir>
#include <QFile>
#include <QStyleFactory>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QFontDatabase>
#include <QCheckBox>
#include <QListWidget>
#include <QDesktopServices>
#include <QStandardPaths>
#include <QScreen>
#include <QSignalBlocker>

#include "config/ConfigManager.h"
#include "config/AppConfig.h"
#include "services/WorkflowManager.h"
#include "services/AutoModeRules.h"
#include "services/RecorderService.h"
#include "services/call/CallSceneController.h"
#include "services/interfaces/live_speech.h"
#include "services/eou/EouModelManager.h"
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include "services/TranscriptionService.h"
#include "services/TextPolishService.h"
#include "services/TranslationService.h"
#include "services/UpdateManager.h"
#include "services/TermsLibraryManager.h"
#include "services/dictionary/DictionaryProfiles.h"
#include "services/ForegroundWindow.h"
#include "services/docs/DocsBridge.h"
#include "ui/controls/DocsSetupDialog.h"
#include "ui/controls/CaptionPreview.h"
#include "ui/controls/HoldRecordingBadge.h"
#include "services/MouseHook.h"
#include "services/MouseHoldGesture.h"
#include "ui/format/CaptionPlacement.h"
#include "snippets/SnippetStore.h"
#include "services/PrefixWatcher.h"
#include "services/SnippetPaster.h"
#include "translation/BergamotWorkerClient.h"
#include "installers/TranslationModelInstaller.h"
#include "installers/TranslationModelStore.h"
#include "translation/LanguageRouting.h"
#include "utils/AppLifecycle.h"
#include "utils/Background.h"
#include "utils/Logger.h"
#include "utils/AppPaths.h"
#include "services/interfaces/local_recognizer.h"
#include "sherpa/LocalRecognizerFactory.h"
#include "sherpa/SherpaInstaller.h"
#include "services/call/ListenChannel.h"
#include "sherpa/GpuRuntime.h"
#include "installers/CudaInstaller.h"
#include "sherpa/LanguageCatalog.h"
#include "sherpa/AutoLanguage.h"
#include "services/LiveCaptionPipeline.h"
#include "ui/controls/LiveOverlay.h"
#include "ui/controls/ControlBar.h"
#include "ui/controls/ToggleLink.h"
#include "ui/controls/Appearance.h"
#include "ui/controls/FirewallCard.h"
#include "ui/controls/SnippetSuggestBar.h"
#include "ui/controls/SnippetSearchPopup.h"
#include "ui/pages/SnippetWidget.h"
#include "ui/pages/FileTranscribeWidget.h"
#include "ui/pages/TermWidget.h"
#include "ui/pages/AboutPage.h"
#include "ui/pages/LiveTranscriptWidget.h"
#include "ui/models/DictationHistoryModel.h"
#include "ui/models/ModelDownloadTracker.h"
#include "ui/models/LiveCaptionModel.h"
#include "services/ollama/DedicatedOllama.h"
#include "services/ollama/OllamaClient.h"
#include "services/textpolish/OpenAiProvider.h"
#include "services/textpolish/AiStagePlan.h"
#include "services/ollama/OllamaCatalog.h"
#include "ui/controls/ModelComboBox.h"
#include "utils/OllamaApp.h"
#include "ui/controls/SettingsBinder.h"
#include "ui/controls/UiFont.h"
#include "ui/controls/WheelGuard.h"
#include "ui/controls/WindowFontFitter.h"
#include "ui/controls/ExpandPanel.h"
#include "ui/controls/FloatingWindow.h"
#include "ui/controls/ToolIcon.h"
#include "ui/controls/AnimatedCheckbox.h"
#include "ui/infobar/inforbarmanager.h"
#include "ui/infobar/inforposmanager.h"
#include "ui/infobar/inforbar.h"

namespace {
QStringList recognitionRepos(const AppConfig& cfg) {
    return AutoModeRules::recognitionRepos(
        cfg, ModelRegistry::FindByDisplayName(cfg.sherpa.languageModel, cfg.sherpa.localModelRepoId));
}
}

MainWin::MainWin(QWidget *parent) : QMainWindow(parent), ui(new Ui::MainWin) {
  ui->setupUi(this);
  m_fontFitter = new WindowFontFitter(this, [this]() { fitToScreen(); });

  ui->ai_vocabulary_edit->setReadOnly(true);
  ui->config_log_edit->setReadOnly(true);
  ui->grop_key_label->setVisible(false);
  ui->grop_key_edit->setVisible(false);
  ui->gladia_key_edit->setVisible(false);
  ui->gladia_key_label->setVisible(false);
  ui->gemini_key_edit->setVisible(false);
  ui->gemini_key_label->setVisible(false);
  ui->grop_key_test_btn->setVisible(false);
  ui->gladia_key_test_btn->setVisible(false);
  ui->gemini_key_test_btn->setVisible(false);

  initSystemTray();
  initialize();
  setupUiConnections();
  registerSettings();
  onLoadConfig();
  alignSettingsCards();

  // 可能从任何线程来，回到界面线程再弹提示；一直出错时别刷屏
  Background::setFailureHandler([self = QPointer<MainWin>(this)](const QString&) {
      QMetaObject::invokeMethod(qApp, [self]() {
          if (!self || (self->m_failureNotifyTimer.isValid() && self->m_failureNotifyTimer.elapsed() < 30000)) return;
          self->m_failureNotifyTimer.start();
          self->notify(NotifyLevel::Error, QStringLiteral("刚才的操作出错了"),
                       QStringLiteral("程序内部出错，这一步没有完成，其他功能不受影响；反复出现请重启软件"));
      }, Qt::QueuedConnection);
  });
  QTimer::singleShot(0, this, &MainWin::reportLastCrash);
}

namespace {
void alignColumns(const QList<QGridLayout*>& grids, const QList<int>& cols)
{
    for (int col : cols) {
        int width = 0;
        for (QGridLayout* grid : grids) {
            for (int i = 0; i < grid->count(); ++i) {
                int r, c, rowSpan, colSpan;
                grid->getItemPosition(i, &r, &c, &rowSpan, &colSpan);
                if (c == col && colSpan == 1 && grid->itemAt(i)->widget() && !grid->itemAt(i)->widget()->isHidden())
                    width = std::max(width, grid->itemAt(i)->widget()->sizeHint().width());
            }
        }
        for (QGridLayout* grid : grids) grid->setColumnMinimumWidth(col, width);
    }
}
} // namespace

void MainWin::alignSettingsCards()
{
    alignColumns({ ui->device_card_layout, ui->recording_card_layout, ui->live_caption_card_layout,
                   ui->shortcut_card_layout, ui->mouse_hold_card_layout }, { 0, 3 });
    for (QGridLayout* grid : { ui->device_card_layout, ui->recording_card_layout, ui->live_caption_card_layout,
                               ui->shortcut_card_layout, ui->mouse_hold_card_layout })
        grid->setColumnMinimumWidth(2, 24);

    alignColumns({ ui->device_card_layout, ui->recording_card_layout,
                   ui->live_caption_card_layout, ui->shortcut_card_layout, ui->mouse_hold_card_layout }, { 0 });
    alignColumns({ ui->ai_service_card_layout, ui->polish_card_layout, ui->translate_card_layout }, { 0, 2 });
}

void MainWin::initialize() {
    const auto fillMicrophones = [this]() {
        QComboBox* combo = ui->recording_equ_comb;
        const QSignalBlocker blocker(combo);
        const QString current = combo->currentText();
        combo->clear();
        combo->addItems(AudioRecorderService::availableMicrophones());
        if (current.isEmpty()) return;
        // 所选设备暂时不在（驱动重启中）也保留选择
        if (combo->findText(current) < 0) combo->addItem(current);
        combo->setCurrentText(current);
    };
    fillMicrophones();
    connect(new QMediaDevices(this), &QMediaDevices::audioInputsChanged, this, fillMicrophones);

    setupLanguageCombo();
    ui->model_list_widget->setLanguage(currentLanguageKey());

    setupAppearanceUi();
    retranslateDynamicItems();

    m_networkManager = new QNetworkAccessManager(this);

    const AppConfig& config = ConfigManager::instance().config();
    m_textPolishService = new TextPolishService(m_networkManager, this);
    m_ollamaClient = new OllamaClient(m_networkManager, this);
    m_ollamaClient->setBaseUrl(config.polish.current().url);
    DedicatedOllama::Options dedicatedOptions;
    dedicatedOptions.cliPath = dedicatedOllamaCli();
    dedicatedOptions.stateFile = AppPaths::dedicatedOllamaStateFile();
    m_dedicatedOllama = new DedicatedOllama(dedicatedOptions, this);
    m_textPolishService->setDedicatedOllama(m_dedicatedOllama);
    // 重新下载过的模型文件变了，要重新解析
    connect(m_ollamaClient, &OllamaClient::pullFinished, this, [this](const QString&, bool ok) {
        if (ok) m_dedicatedOllama->forgetModels();
    });
    {
        QFile manifestFile(QStringLiteral(":/translation_models.json"));
        manifestFile.open(QIODevice::ReadOnly);
        m_translationInstaller = new TranslationModelInstaller(
            m_networkManager, AppPaths::translationModelsDir(),
            TranslationModelStore::parseBundledManifest(manifestFile.readAll()), this);
    }
#ifdef Q_OS_WIN
    const QString workerName = QStringLiteral("translate_worker.exe");
#else
    const QString workerName = QStringLiteral("translate_worker");
#endif
    TranslationModelInstaller* installer = m_translationInstaller;
    ITranslationBackend* translationBackend = new BergamotWorkerClient(
        BergamotWorkerClient::RouteProvider{
            [installer](const QString& from, const QString& to) { return planRoute(from, to, installer->knownPairs()); },
            [installer](const QString& from, const QString& to) { return installer->isInstalled(from, to); },
            [installer](const QString& from, const QString& to) { return installer->writeConfigFile(from, to); } },
        QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(workerName), this);


    m_translationService = new TranslationService(translationBackend, this);
    m_recorderService = new AudioRecorderService(config, this);
    m_sherpaManager = createLocalRecognizer(this);
    m_sherpaInstaller = new SherpaInstaller(m_networkManager, this);
    m_cudaInstaller = new CudaInstaller(m_networkManager, m_sherpaInstaller, this);
    m_gpuRuntime = new GpuRuntime(this);
    m_gpuRuntime->setInstaller(m_cudaInstaller);
    m_gpuRuntime->setDetector([] { return CudaInstaller::detectGpuEnvironment(true); });

    m_transcriptionService = new TranscriptionService(m_networkManager, m_sherpaManager, m_textPolishService,
                                                      m_translationService, config, this);
    m_dictionaries = new DictionaryProfiles(AppPaths::dictionariesDir(), AppPaths::termsFile(), this);
    m_termsManager = m_dictionaries->library(DictionaryProfiles::defaultId());
    m_updateManager = new UpdateManager(m_networkManager, this);
    ui->about_page->setUpdateManager(m_updateManager);

    m_workflow = new WorkflowManager(config, this);
    m_workflow->initialize(m_recorderService, m_transcriptionService, m_sherpaManager);


    m_liveOverlay = new LiveOverlay();
    // 在悬浮窗上拖动手柄、双击手柄恢复默认：位置写回配置，设置页的缩略图跟着动
    connect(m_liveOverlay, &LiveOverlay::placementChanged, this, [this](const QPointF& p) {
        AppConfig& cfg = ConfigManager::instance().config();
        cfg.liveCaptionX = p.x();
        cfg.liveCaptionY = p.y();
        ui->caption_position_picker->setPlacement(p);
        applySettings(SettingsBinder::LiveCaption);
    });
    m_liveOverlay->setPauseEnabled(false);   // 听写还没开始
    // 拖出来的大小记在 ini 里（逻辑像素），双击回到自动大小时删掉
    m_liveOverlay->setUserSize(FloatingWindow::loadSize(QStringLiteral("LiveOverlay")).value_or(QSize()));
    connect(m_liveOverlay, &LiveOverlay::userSizeChanged, this, [this](const QSize& size) {
        if (size.isEmpty()) FloatingWindow::clearSize(QStringLiteral("LiveOverlay"));
        else FloatingWindow::saveSize(QStringLiteral("LiveOverlay"), size);
        if (m_suggestBar->isVisible()) placeSuggestBar();
    });
    // 没有托盘的桌面隐藏后没有地方能再叫出来，那就不给隐藏按钮
    m_liveOverlay->setHideButtonEnabled(QSystemTrayIcon::isSystemTrayAvailable());
    connect(m_liveOverlay, &LiveOverlay::hiddenByUser, this, [this]() {
        notify(NotifyLevel::Info, QStringLiteral("语音识别窗口已隐藏"), QStringLiteral("可在系统托盘图标的右键菜单中重新显示"));
    });
    m_controlBar = new ControlBar();
    m_transcriptWidget = new LiveTranscriptWidget();
    m_termWidget = new TermWidget();
    m_fileWidget = new FileTranscribeWidget();
    m_panel = new ExpandPanel();
    m_panel->setPages(m_transcriptWidget, m_termWidget, m_fileWidget);
    m_formSwitchBtn = new QToolButton(ui->tabWidget);   // Designer 不能设置标签栏角落控件，只能在代码里加
    m_formSwitchBtn->setAutoRaise(true);
    m_formSwitchBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_formSwitchBtn->setIconSize(QSize(22, 22));
    m_formSwitchBtn->setCursor(Qt::PointingHandCursor);
    m_formSwitchBtn->setText(tr("Compact mode"));
    m_formSwitchBtn->setToolTip(tr("Switch to the compact toolbar"));
    refreshFormSwitchIcon();
    ui->tabWidget->setCornerWidget(m_formSwitchBtn, Qt::TopRightCorner);
    connect(m_formSwitchBtn, &QToolButton::clicked, this, &MainWin::switchToBar);
    m_panel->attachTo(m_controlBar);
    m_liveCaption = new LiveCaptionPipeline(m_recorderService, m_workflow, m_transcriptionService, this);
    m_captionModel = m_liveCaption->model();
    m_history = new DictationHistoryModel(this);
    m_captionModel->setTextFilter([](const QString& text) {
        return TermsLibraryManager::applyReplaceRules(text, ConfigManager::instance().config().replaceRules);
    });

    QTimer::singleShot(2000, this, [this]() { 
        if (ConfigManager::instance().config().skipUpdateReminder) {
            LOG_INFO("Update available but skipped per user preference");
            return;
        }
        m_updateManager->checkForUpdates(); 
    });

    // VAD 模型缺失时自动补下载，避免用户卡在"请先下载模型"提示上
    m_sherpaInstaller->ensureVadModel();
    ui->gpu_backend_widget->setGpuRuntime(m_gpuRuntime);
    m_termWidget->setDictionaryProfiles(m_dictionaries);
    m_snippetStore = new SnippetStore(AppPaths::snippetsFile());
    if (!m_snippetStore->load()) {
        LOG_WARN("Snippet library is damaged, falling back to defaults in memory");
        const QString backup = m_snippetStore->backupPath();
        QTimer::singleShot(1500, this, [this, backup]() {
            notify(NotifyLevel::Error, QStringLiteral("话术库读取失败"),
                   backup.isEmpty() ? QStringLiteral("无法读取或备份原文件，本次运行不会保存话术修改")
                                    : QStringLiteral("原文件已备份到 %1，当前显示默认内容")
                                          .arg(QDir::toNativeSeparators(backup)));
        });
    }
    m_snippetPaster = new SnippetPaster(m_snippetStore, m_networkManager, this);
    m_suggestBar = new SnippetSuggestBar();
    m_searchPopup = new SnippetSearchPopup(m_snippetStore, m_snippetPaster);
    m_prefixWatcher = new PrefixWatcher(this);
    ui->snippet_widget->setSnippetStore(m_snippetStore);
    m_fileWidget->setServices(m_networkManager, m_transcriptionService, m_sherpaManager,
                              &ConfigManager::instance().config());
    m_transcriptWidget->setSessionFile(AppPaths::transcriptFile());
    m_transcriptWidget->setSettingsFile(ConfigManager::configFilePath());
}

void MainWin::setupUiConnections(){
    auto& configManager = ConfigManager::instance();

	connect(ui->shortcut_edit, &ShortcutEdit::hotkeyActivated, this, &MainWin::onHotkeyPressed);
	ui->shortcut_edit->setClearable(false);

    m_mouseHook = new MouseHook(this);
    m_holdGesture = new MouseHoldGesture(this);
    m_holdBadge = new HoldRecordingBadge();
    connect(m_mouseHook, &MouseHook::buttonPressed, m_holdGesture, &MouseHoldGesture::onButtonPressed);
    connect(m_mouseHook, &MouseHook::buttonReleased, m_holdGesture, &MouseHoldGesture::onButtonReleased);
    connect(m_holdGesture, &MouseHoldGesture::holdStarted, this, &MainWin::onMouseHoldStarted);
    connect(m_holdGesture, &MouseHoldGesture::holdEnded, this, &MainWin::onMouseHoldEnded);
    connect(m_mouseHook, &MouseHook::failed, this, [this](int code) {
        m_mouseHook->stop();
        notify(NotifyLevel::Warning, QStringLiteral("鼠标长按录音不可用"), MouseHook::describeError(code));
    });
    connect(ui->mouse_hold_checkbox, &QCheckBox::toggled, this, [this](bool on) {
        for (QWidget* w : std::initializer_list<QWidget*>{ ui->label_mouse_hold_time, ui->mouse_hold_time }) w->setEnabled(on);
    });

    // 在位置选择器里拖字幕条：在真实屏幕的对应位置画一条示例字幕，大小跟随当前字号（缩略图里的字幕条只是把手，大小固定）
    m_captionPreview = new CaptionPreview(this);
    auto syncCaptionCardSize = [this]() { m_captionPreview->setFontSize(ui->live_caption_font_spin->value()); };
    syncCaptionCardSize();
    connect(ui->live_caption_font_spin, &QSpinBox::valueChanged, this, syncCaptionCardSize);
    connect(ui->caption_position_picker, &CaptionPositionPicker::previewRequested, this, [this](const QPointF& placement) {
        QScreen* screen = ui->caption_position_picker->screen();
        if (!screen) screen = QGuiApplication::primaryScreen();
        m_captionPreview->showAt(screen->availableGeometry(), placement);
    });
    connect(ui->caption_position_picker, &CaptionPositionPicker::previewEnded, m_captionPreview, &QWidget::hide);

    connect(ui->live_caption_checkbox, &QCheckBox::toggled, this, [this](bool on) {
        const QList<QWidget*> options{ ui->label_live_caption_font, ui->live_caption_font_spin,
                                       ui->label_live_caption_position, ui->caption_position_picker };
        for (QWidget* w : options) w->setEnabled(on);
    });

    connect(ui->identification_backend_comb, &QComboBox::currentIndexChanged, this, [this](int index) {
        const auto backend = static_cast<AsrBackendKind>(index);
        const struct { AsrBackendKind kind; QList<QWidget*> row; } keyRows[] = {
            { AsrBackendKind::Groq,   { ui->grop_key_label, ui->grop_key_edit, ui->grop_key_test_btn } },
            { AsrBackendKind::Gladia, { ui->gladia_key_label, ui->gladia_key_edit, ui->gladia_key_test_btn } },
            { AsrBackendKind::Gemini, { ui->gemini_key_label, ui->gemini_key_edit, ui->gemini_key_test_btn } },
        };
        // 避免出现闪烁的问题
        QWidget* page = ui->tabWidget;
        page->setUpdatesEnabled(false);
        for (const auto& r : keyRows) {
            for (QWidget* w : r.row) w->setVisible(r.kind == backend);
        }
        for (QWidget* w : std::initializer_list<QWidget*>{ ui->local_model_panel, ui->label_9, ui->language_comb,
                                                          ui->open_path_btn, ui->uninstall_sherpa_btn }) {
            w->setVisible(backend == AsrBackendKind::Sherpa);
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        page->setUpdatesEnabled(true);
    });

    const struct { QPushButton* btn; QLineEdit* edit; AsrBackendKind kind; } keyTests[] = {
        { ui->grop_key_test_btn,   ui->grop_key_edit,   AsrBackendKind::Groq },
        { ui->gladia_key_test_btn, ui->gladia_key_edit, AsrBackendKind::Gladia },
        { ui->gemini_key_test_btn, ui->gemini_key_edit, AsrBackendKind::Gemini },
    };
    for (const auto& t : keyTests) {
        connect(t.btn, &QPushButton::clicked, this, [this, btn = t.btn, edit = t.edit, kind = t.kind]() {
            btn->setEnabled(false);
            m_transcriptionService->testKey(kind, edit->text().trimmed(), [this, btn](bool ok, const QString& cause) {
                btn->setEnabled(true);
                if (ok) notify(NotifyLevel::Success, tr("Key 可用"));
                else notify(NotifyLevel::Error, tr("Key 测试失败"), cause);
            });
        });
    }

    connect(ui->uninstall_sherpa_btn, &QPushButton::clicked, this, [this]() {
        const auto blocked = [this]() {
            if (isRecognitionBusy()) {
                notify(NotifyLevel::Error, QStringLiteral("识别中，暂不能卸载"), QStringLiteral("请等录音或转录结束后再卸载模型"));
                return true;
            }
            // 连“安装中”标记一起删掉的话，还在写的那个模型最后会缺文件却显示已安装
            if (m_sherpaInstaller->isWritingModels()) {
                notify(NotifyLevel::Error, QStringLiteral("模型正在下载或解压"), QStringLiteral("请等它结束后再全部卸载"));
                return true;
            }
            return false;
        };
        if (blocked()) return;
        if (QMessageBox::question(this, tr("Uninstall All"),
                                  tr("Delete every downloaded recognition model? They will have to be downloaded again."),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        if (blocked()) return;   // 确认框开着的时候可能刚开始录音或下载
        releaseRecognizersFor({});
        m_sherpaInstaller->uninstallAll();
        ui->model_list_widget->refreshInstalled();
    });

	connect(ui->language_comb, &QComboBox::currentIndexChanged, this, [this](int index) {
		ui->model_list_widget->setLanguage(ui->language_comb->itemData(index).toString());
	});

	connect(ui->model_list_widget, &ModelListWidget::modelActivated, this, &MainWin::onLocalModelActivated);

    m_downloadTracker = new ModelDownloadTracker(this);
    ui->model_list_widget->setDownloadTracker(m_downloadTracker);
    connect(m_sherpaInstaller, &SherpaInstaller::installGroupStarted, m_downloadTracker, &ModelDownloadTracker::onGroupStarted);
    connect(m_sherpaInstaller, &SherpaInstaller::installFileProgress, m_downloadTracker, &ModelDownloadTracker::onFileProgress);
    connect(m_sherpaInstaller, &SherpaInstaller::installFileFinished, m_downloadTracker, &ModelDownloadTracker::onFileFinished);
    connect(m_sherpaInstaller, &SherpaInstaller::installFileError, m_downloadTracker, &ModelDownloadTracker::onFileError);
    connect(m_sherpaInstaller, &SherpaInstaller::extractStarted, m_downloadTracker, &ModelDownloadTracker::onExtractStarted);
    connect(m_sherpaInstaller, &SherpaInstaller::extractProgress, m_downloadTracker, &ModelDownloadTracker::onExtractProgress);
    connect(m_sherpaInstaller, &SherpaInstaller::installGroupFinished, m_downloadTracker, &ModelDownloadTracker::onGroupFinished);
    connect(m_sherpaInstaller, &SherpaInstaller::installCancelled, m_downloadTracker, &ModelDownloadTracker::markCancelled);
    connect(m_downloadTracker, &ModelDownloadTracker::changed, this, &MainWin::refreshAutoDownloadProgress);
    connect(ui->model_list_widget, &ModelListWidget::uninstallRequested, this, &MainWin::onModelUninstallRequested);
    connect(ui->model_list_widget, &ModelListWidget::cancelRequested, m_sherpaInstaller, &SherpaInstaller::cancelInstall);
    connect(ui->model_list_widget, &ModelListWidget::retryRequested, m_sherpaInstaller, &SherpaInstaller::installModel);

    // 标点模型是点识别模型时顺带下载的：点已装好的模型会马上弹“模型下载完成”，提示里不说清就会以为标点也好了
    connect(m_sherpaInstaller, &SherpaInstaller::installGroupStarted, this, [=](const QString& repoId) {
        if (repoId == ModelRegistry::NeuralPunctModel::repoId)
            notify(NotifyLevel::Info, QStringLiteral("开始下载标点模型..."), QStringLiteral("约 280 MB，下载完会再提示"));
        else notify(NotifyLevel::Info, tr("开始下载模型..."));
    });
    connect(m_sherpaInstaller, &SherpaInstaller::installCancelled, this, [this](const QString&) { m_userCancelledInstall = true; });
    connect(m_sherpaInstaller, &SherpaInstaller::extractFailed, this, [this](const QString& repoId, const QString& cause) {
        m_installFailCause.insert(repoId, cause);
    });
    connect(m_sherpaInstaller, &SherpaInstaller::installGroupFinished, this, [=](const QString& repoId, bool success, const QString&) {
        if (repoId == m_autoGpuRepoId) m_autoGpuRepoId.clear();
        ui->model_list_widget->refreshInstalled();
        const QString extractCause = m_installFailCause.take(repoId);
        const bool punct = repoId == ModelRegistry::NeuralPunctModel::repoId;
        if (punct) {
            // 识别模型已经装好的话不会再加载，要补一次才用得上标点；识别模型本身不会重新加载。
            // 没下成也补：留着的文件可能是用户自己拷回来的好文件
            if (m_sherpaManager->isModelLoaded() || m_sherpaManager->loadPending()) requestPreload();
            if (m_listen) m_listen->loadPunctuation();
        }
        if (success) notify(NotifyLevel::Success, punct ? QStringLiteral("标点模型下载完成") : tr("模型下载完成"));
        else if (m_userCancelledInstall) notify(NotifyLevel::Info, tr("已取消下载"));   // 取消不是失败，不弹错误
        else if (!extractCause.isEmpty()) notify(NotifyLevel::Error, punct ? QStringLiteral("标点模型安装失败") : tr("模型解压失败"), extractCause);
        else notify(NotifyLevel::Error, punct ? QStringLiteral("标点模型下载失败") : tr("模型下载失败"), tr("请检查网络后重试"));
        m_userCancelledInstall = false;
    });
    connect(m_sherpaInstaller, &SherpaInstaller::vadModelReady, this, [this](bool success, const QString&) {
        if (success) {
            LOG_INFO("VAD model ready, rebuilding VAD detector");
            m_workflow->applyRecorderConfig();
        } else {
            notify(NotifyLevel::Error, tr("VAD 模型下载失败"), tr("请检查网络后重试，或前往 \"下载列表\" 查看进度"));
        }
    });
    connect(m_sherpaManager, &LocalRecognizer::loadFailed, this, [this](const QString& title, const QString& cause) {
        notify(NotifyLevel::Error, title, cause);
    });
    qRegisterMetaType<GpuLoadResult>();
    connect(m_sherpaManager, &LocalRecognizer::loadProviderResolved, this,
            [this](const GpuLoadResult& result) {
                m_gpuRuntime->reportLoadResult(result);
                m_lastLoadOk = result.success;
            });
    // 等真的加载完再报成功；后面还有加载在排队时，这次的结果不是用户最后选的那个
    connect(m_sherpaManager, &LocalRecognizer::modelLoadFinished, this, [this]() {
        const bool ok = std::exchange(m_lastLoadOk, false);
        if (!m_announceLoad || m_sherpaManager->loadPending()) return;
        m_announceLoad = false;
        // 界面卡顿时这条通知可能迟到，期间模型又没了就不能再报成功
        if (ok && m_sherpaManager->isModelLoaded()) notify(NotifyLevel::Info, tr("模型加载成功"));
    });

    connect(ui->open_path_btn, &QPushButton::clicked, this, [this]() {
        QString modelPath = ModelConfigFactory::getSherpaModel();
        QString nativePath = QDir::toNativeSeparators(modelPath);
        QUrl url = QUrl::fromLocalFile(nativePath);
        bool success = QDesktopServices::openUrl(url);
        if (!success) {
            LOG_ERROR(QString("Failed to open path! Original: %1, converted URL: %2").arg(modelPath).arg(url.toString()));
        }
    });

    connect(ui->gpu_backend_widget, &GpuBackendWidget::detectFinished, this, [this](bool result) {
        ConfigManager::instance().config().sherpa.useGpu = result;
        ConfigManager::instance().save();
        // 检测结果可能把模式改回 CPU 而不发 computeModeChanged，列表的 GPU 提示要跟上
        ui->model_list_widget->setGpuMode(result);
        onGpuDetectionFinished(result);
    });

    connect(ui->check_connection_btn, &QPushButton::clicked, this, [this]() {
        const AiEngine engine = selectedAiEngine();
        if (engine == AiEngine::Ollama && m_ollamaMissing) {
            QDesktopServices::openUrl(QUrl(QStringLiteral("https://ollama.com/download")));
            return;
        }
        if (engine == AiEngine::Ollama && m_ollamaStopped) {
            if (!launchOllama()) {
                notify(NotifyLevel::Error, QStringLiteral("无法打开 Ollama"), QStringLiteral("请手动启动 Ollama 后重试"));
                return;
            }
            m_ollamaStartChecks = 15;
            updateConnectionButton();
            m_ollamaClient->checkService();
            return;
        }
        if (engine == AiEngine::Ollama) m_ollamaClient->checkService();
        if (!m_textPolishService->capabilities(engine).canTest) return;

        const PolishConfig& polish = ConfigManager::instance().config().polish;
        TextPolishService::RequestParams params = TextPolishService::paramsFor(polish);
        params.aiEngine = engine;
        // 地址、密钥直接取输入框当前内容：它们是"提交时才写进配置"，刚输入完就点测试时配置里还是旧值
        if (ui->api_key_edit->isVisible()) params.apiKey = ui->api_key_edit->text();
        params.customUrl = ui->api_url_edit->text();
        params.allowSelfSigned = ui->allow_self_signed_checkbox->isChecked();
        params.targetLang = polish.cloudTargetLang();
        m_textPolishService->testConnection(params);
    });

    // 测试结果必须让用户看到，不能只写日志
    connect(m_textPolishService, &TextPolishService::connectionTested, this, [this](bool ok, const QString& message) {
        notify(ok ? NotifyLevel::Success : NotifyLevel::Error, ok ? QStringLiteral("连接成功") : QStringLiteral("连接失败"), message);
    });

    connect(ui->enable_enhancement_checkbox, &QCheckBox::toggled, this, [this]() { updateAiEngineUi(); });

    connect(ui->ai_style_comb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        updateAiEngineUi();
    });
    connect(ui->translate_enabled_checkbox, &QCheckBox::toggled, this, [this](bool on) {
        AppConfig& cfg = ConfigManager::instance().config();
        // 下拉里没有"不翻译"项：旧配置里的"不翻译"在开启时换成当前显示的语言，否则开关开着却不翻译
        if (on && !m_loadingSettings && (cfg.polish.targetLang.isEmpty() || cfg.polish.targetLang == QStringLiteral("不翻译"))) {
            cfg.polish.targetLang = ui->translate_language_comb->currentData().toString();
            ConfigManager::instance().save();
        }
        updateAiEngineUi();
        refreshTranscriptLanguages();
        updateVoiceLanguage();
    });
    ui->translate_language_comb->setBadgeProvider([this](const QString& key) { return translationBadge(key); });
    connect(ui->translate_language_comb, &ModelComboBox::downloadRequested, this, [this](const QString& key) {
        m_translationInstaller->install(planRoute(resolveSourceCode({}, recognitionLanguageCode()),
                                                  languageCodeForStored(key), m_translationInstaller->knownPairs()));
        updateTranslationUi();
    });
    // activated 只由用户点选触发：加载设置、交换语言等程序改动不会开始下载
    connect(ui->translate_language_comb, &QComboBox::activated, this, [this]() {
        if (selectedAiEngine() != AiEngine::Local || !ui->translate_enabled_checkbox->isChecked()) return;
        const TranslationRoute route = currentTranslationRoute();
        if (route.kind != RouteKind::Direct && route.kind != RouteKind::Pivot) return;
        m_translationInstaller->install(route);
        updateTranslationUi();
    });
    connect(ui->translate_language_comb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        if (!m_loadingSettings) updateTranslationUi();
    });
    connect(ui->language_comb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        if (m_loadingSettings) return;
        rebuildTranslationLanguages();
        updateTranslationUi();
    });
    connect(m_translationInstaller, &TranslationModelInstaller::installGroupStarted, this,
            [this](const QString&, const QString&, int totalFiles) {
                m_translateProgress.start(totalFiles);
                ui->translate_progress_bar->setValue(0);
                updateTranslationUi();
            });
    connect(m_translationInstaller, &TranslationModelInstaller::installFileProgress, this,
            [this](const QString&, const QString& filename, qint64, qint64, int overallPercent) {
                m_translateProgress.update(filename, overallPercent);
                ui->translate_progress_bar->setValue(m_translateProgress.percent());
                updateTranslationUi();
            });
    connect(m_translationInstaller, &TranslationModelInstaller::installFileFinished, this,
            [this]() { m_translateProgress.fileFinished(); });
    connect(m_translationInstaller, &TranslationModelInstaller::installGroupFinished, this, [this]() { updateTranslationUi(); });

    connect(ui->ai_engine_comb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (!m_loadingSettings) rebuildTranslationLanguages();
        if (!m_loadingSettings) onAiEngineChosen(static_cast<AiEngine>(index));
        updateAiEngineUi();
        if (m_loadingSettings) return;
        if (static_cast<AiEngine>(index) == AiEngine::Local)
            leaveAutoLanguage(QStringLiteral("本地离线翻译引擎不支持自动识别语言"));
        if (static_cast<AiEngine>(index) == AiEngine::Ollama) {
            m_ollamaClient->setBaseUrl(ConfigManager::instance().config().polish.current().url);
            m_ollamaClient->checkService();
        }
        requestModelList();
    });

    connect(m_textPolishService, &TextPolishService::modelsFetched, this, [this](bool success, const QStringList& models, const QString&) {
        const bool ollama = selectedAiEngine() == AiEngine::Ollama;
        const bool listed = success && !models.isEmpty();
        m_modelListStale = !listed;
        if (!listed) {
            // 具体原因由各 provider 写日志；这里不清空下拉框，已保存的模型照常显示、照常使用
            LOG_ERROR(QString("Failed to fetch model list: engine=%1 success=%2 count=%3")
                          .arg(static_cast<int>(selectedAiEngine())).arg(success).arg(models.size()));
            if (!ollama) {
                rebuildPolishModelCombo({}, false);
                rebuildTranslateModelCombo({});
                return;
            }
        } else {
            LOG_INFO(QString("Fetched model list successfully: %1 models").arg(models.size()));
        }
        if (ollama && success) {
            ui->ai_model_comb->setInstalled(models);
            ui->translate_model_comb->setInstalled(models);
        }
        const QStringList installed = success ? models : QStringList();
        rebuildTranslateModelCombo(installed);
        rebuildPolishModelCombo(installed, listed);
    });

    connect(m_updateManager, &UpdateManager::updateAvailable, this, &MainWin::onUpdateFound);
    connect(m_updateManager, &UpdateManager::downloadFinished, this, &MainWin::onUpdateDownloaded);

    connect(&Logger::instance(), &Logger::newLogEntry, this, &MainWin::onNewLogEntry, Qt::QueuedConnection);

    connect(m_workflow, &WorkflowManager::transcriptionResultReady, m_history, [this](const QString& text) { m_history->add(text); });

    // utteranceTranslated 在 transcriptionResultReady 之前同步发出：先补全并记下最终文字，结果到达时据此不再另起一行
    connect(m_workflow, &WorkflowManager::utterancePending, this,
            [this](quint64 seq, const QString& source, const QString& language) {
                m_transcriptWidget->appendPending(seq, source, language);
            });
    connect(m_workflow, &WorkflowManager::utteranceTranslated, this,
            [this](quint64 seq, const QString& source, const QString& finalText, const QString& language) {
                m_transcriptWidget->completePending(seq, source, finalText, language);
                m_liveShownText = finalText;
                m_liveShownValid = true;
            });
    ui->voice_card->setServices(m_networkManager, ui->output_equ_comb);
    setupCallSceneUi();
    m_eouModels = new EouModelManager(m_networkManager, this);
    connect(m_eouModels, &EouModelManager::ready, this, &MainWin::loadEouClassifier);
    m_eouModels->ensure(LanguageCatalog::codeOf(currentLanguageKey()));
    connect(m_workflow, &WorkflowManager::utteranceTranslated, this,
            [this](quint64 seq, const QString& source, const QString& finalText, const QString& language) {
                // 自动模式下译文的语言逐句在变，音色只有一种，不朗读
                if (language.isEmpty()) ui->voice_card->speakTranslation(seq, source, finalText);
            });
    connect(ui->voice_card, &VoiceOutputCard::voiceStateChanged, m_transcriptWidget, &LiveTranscriptWidget::setVoiceState);
    connect(ui->voice_card, &VoiceOutputCard::activeChanged, m_transcriptWidget, &LiveTranscriptWidget::setVoiceColumnVisible);
    m_transcriptWidget->setVoiceColumnVisible(ui->voice_card->isActive());
    connect(m_transcriptWidget, &LiveTranscriptWidget::speakRequested, this, [this](const QString& text, const QString& targetKey) {
        if (targetKey.isEmpty()) {
            ui->voice_card->speakText(text);
            return;
        }
        const QString title = QStringLiteral("无法翻译后朗读");
        if (!m_transcriptionService->fileTranslationActive()) {
            notify(NotifyLevel::Error, title, QStringLiteral("翻译不可用，请检查目标语言和翻译引擎设置"));
            return;
        }
        const QString code = languageCodeForStored(targetKey);
        m_transcriptionService->translateTo(text, targetKey, [this, title, code](bool ok, const QString& translated, const QString& error) {
            if (ok) ui->voice_card->speakText(translated, code);
            else notify(NotifyLevel::Error, title, error);
        });
    });
    connect(ui->voice_card, &VoiceOutputCard::errorOccurred, this,
            [this](const QString& title, const QString& cause) { notify(NotifyLevel::Error, title, cause); });
    connect(m_workflow, &WorkflowManager::transcriptionResultReady,
            m_transcriptWidget, [this](const QString& text) {
                const bool alreadyShown = m_liveShownValid && m_liveShownText == text;
                m_liveShownValid = false;
                m_liveShownText.clear();
                if (!alreadyShown) m_transcriptWidget->appendUtterance(text);
            });

    connect(m_transcriptWidget, &LiveTranscriptWidget::startRequested, this, &MainWin::startLive);
    connect(m_transcriptWidget, &LiveTranscriptWidget::stopRequested, this, &MainWin::stopLive);
    setupListenChannel();
    connect(m_transcriptWidget, &LiveTranscriptWidget::copied, this,
            [this](const QString& title) { notify(NotifyLevel::Success, title); });
    connect(m_transcriptWidget, &LiveTranscriptWidget::errorOccurred, this,
            [this](const QString& title, const QString& cause) { notify(NotifyLevel::Error, title, cause); });
    // 只通知工作流不写配置：启动时 ToggleLink 初始同步会走到这里，此时配置未载入，保存会用默认值覆盖用户设置
    connect(m_transcriptWidget, &LiveTranscriptWidget::injectToggled, this,
            [this](bool on) { m_workflow->setInjectEnabled(on); });
    m_workflow->setInjectEnabled(m_transcriptWidget->injectToForeground());

    ToggleLink::connect(m_controlBar->toggleButton(ControlBar::Toggle::Enhance), ui->enable_enhancement_checkbox);
    ToggleLink::connect(m_controlBar->toggleButton(ControlBar::Toggle::Translate), ui->translate_enabled_checkbox);
    ToggleLink::connect(m_controlBar->toggleButton(ControlBar::Toggle::Inject), ui->inject_checkbox);
    ToggleLink::connect(ui->inject_toggle_btn, ui->inject_checkbox);
    ToggleLink::connect(m_transcriptWidget->injectCheckBox(), ui->inject_checkbox);

    connect(m_controlBar, &ControlBar::startRequested, this, [this]() { startDictation(); });
    connect(m_controlBar, &ControlBar::stopRequested, this, [this]() { stopDictation(); });
    connect(m_controlBar, &ControlBar::settingsRequested, this, &MainWin::switchToSettings);
    connect(m_controlBar, &ControlBar::panelRequested, this, [this](PanelState::Page clicked) {
        m_panel->showPage(PanelState::afterClick(m_panel->page(), clicked));
    });
    connect(m_panel, &ExpandPanel::pageChanged, m_controlBar, &ControlBar::setPanelPage);
    connect(m_fileWidget, &FileTranscribeWidget::busyChanged, m_controlBar, &ControlBar::setFileBusy);
    connect(m_fileWidget, &FileTranscribeWidget::localModelInUse, m_workflow, &WorkflowManager::setPreloadHeld);
    connect(m_controlBar, &ControlBar::quitRequested, this, &MainWin::onQuitApplication);
    connect(m_transcriptWidget, &LiveTranscriptWidget::targetLanguageChosen, this, [this](const QString& key) {
        const int i = ui->translate_language_comb->findData(key);
        if (i >= 0) ui->translate_language_comb->setCurrentIndex(i);
    });
    connect(m_transcriptWidget, &LiveTranscriptWidget::swapLanguagesRequested, this, &MainWin::swapRecognitionAndTarget);
    connect(m_transcriptWidget, &LiveTranscriptWidget::sourceLanguageChosen, this, [this](const QString& key) {
        const int i = ui->language_comb->findData(key);
        if (i < 0) return;
        const bool leavingAuto = ConfigManager::instance().config().autoLanguageActive();
        // 有切换在等时点回现在这个，是反悔了：要顶掉等着的那个
        if (!leavingAuto && i == ui->language_comb->currentIndex() && !m_pendingSwitch.pending()) return;
        runWhenIdle([this, i, leavingAuto]() {
            const bool changed = i != ui->language_comb->currentIndex();
            // 先退出自动模式再改下拉框，否则会当成“在设置页改了语言”弹提示
            if (leavingAuto) setAutoLanguage({}, !changed);
            if (!changed) return;
            ui->language_comb->setCurrentIndex(i);
            onLocalModelActivated();
        }, !leavingAuto);   // 手动模式可能改录麦克风、把字打进别的软件，不能不问就接着录
    });
    connect(m_transcriptWidget, &LiveTranscriptWidget::autoLanguageChosen, this, &MainWin::chooseAutoLanguage);
    // 自动模式只用本地识别和 AI 翻译引擎。这里比写配置的绑定先执行，看下拉框的新值
    connect(ui->identification_backend_comb, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_loadingSettings && static_cast<AsrBackendKind>(index) != AsrBackendKind::Sherpa)
            leaveAutoLanguage(QStringLiteral("自动识别语言只支持本地识别"));
    });
    connect(m_controlBar, &ControlBar::hideRequested, this, &MainWin::hideControlBar);
    m_controlBar->hideAction()->setEnabled(QSystemTrayIcon::isSystemTrayAvailable());
    m_docsBridge = new DocsBridge(this);
    connect(m_docsBridge, &DocsBridge::insertFailed, this, [this](const QString& reason) {
        notify(NotifyLevel::Warning, QStringLiteral("写入 Google 文档失败"),
               QStringLiteral("没写进去的句子已暂存，重新绑定文档后会自动补写。原因：%1").arg(reason));
    });
    connect(m_controlBar, &ControlBar::docsRequested, this, &MainWin::openDocsSetup);
    if (DocsBridge::hasToken()) m_docsBridge->setEnabled(true);

    // 输出卡片里的 Google 文档开关：亮 = 已绑定文档、听写写进文档；点灭 = 停止输出，回到前台注入
    connect(m_docsBridge, &DocsBridge::linkChanged, this, &MainWin::refreshDocsOutputUi);
    connect(ui->docs_toggle_btn, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QMenu menu(ui->docs_toggle_btn);
        menu.addAction(m_docsBridge->isConnected() ? tr("Google Docs Setup...") : tr("Install Google Docs Extension..."),
                       this, &MainWin::openDocsSetup);
        menu.exec(ui->docs_toggle_btn->mapToGlobal(pos));
    });
    connect(ui->docs_toggle_btn, &QPushButton::clicked, this, [this](bool wantOn) {
        if (!wantOn) {
            m_docsBridge->release();
        } else if (m_docsBridge->isConnected()) {
            m_docsBridge->requestBindActive();   // 扩展已连上：直接绑当前 Chrome 标签页，不用再开对话框
        } else {
            openDocsSetup();                     // 还没装扩展：先走安装步骤
        }
        // 绑定要等扩展回应；先按真实状态还原按钮，成功后 linkChanged 再点亮
        refreshDocsOutputUi();
    });
    connect(m_docsBridge, &DocsBridge::bindFailed, this, [this](const QString& reason) {
        if (m_docsDialog && m_docsDialog->isVisible()) return;   // 对话框里已有提示
        notify(NotifyLevel::Warning, QStringLiteral("绑定 Google 文档失败"),
               reason == QLatin1String("notDocs")
                   ? QStringLiteral("当前 Chrome 标签页不是 Google 文档，请先在 Chrome 里打开要写入的文档")
                   : QStringLiteral("原因：%1").arg(reason));
    });
    refreshDocsOutputUi();
    connect(m_controlBar, &ControlBar::alwaysOnTopToggled, this, [this](bool on) {
        ConfigManager::instance().config().barAlwaysOnTop = on;
        ConfigManager::instance().save();
        m_panel->setAlwaysOnTop(on);
    });
    showCurrentForm();

    connect(m_workflow, &WorkflowManager::stateChanged, this, &MainWin::onStateChanged);
    connect(m_workflow, &WorkflowManager::errorOccurred, this, [this](const QString& title, const QString& cause) {
        notify(NotifyLevel::Error, title, cause);
    });
    connect(m_transcriptionService, &TranscriptionService::enhancementFailed, this,
            [this](const QString& cause, bool fileMode) {
                refreshStaleModelList();
                // 文件转录逐段失败会刷屏，只在听写时提示
                if (fileMode) return;
                notify(NotifyLevel::Warning, tr("润色失败，已使用原文"), cause);
            });
    connect(m_translationInstaller, &TranslationModelInstaller::installFailed, this,
            [this](const QString&, const QString&, const QString& cause) {
                notify(NotifyLevel::Error, tr("翻译模型安装失败"), cause);
            });
    connect(m_transcriptionService, &TranscriptionService::translationFailed, this,
            [this](const QString& cause) {
                refreshStaleModelList();
                notify(NotifyLevel::Warning, tr("翻译失败，已使用原文"), cause);
            });

    connect(m_workflow, &WorkflowManager::injectFailed, this, [this](const QString& text) {
        QGuiApplication::clipboard()->setText(text);
        // 连续听写时每句都会失败（如 Linux 还不支持注入），不逐句弹窗
        if (m_injectWarnTimer.isValid() && m_injectWarnTimer.elapsed() < 10000) return;
        m_injectWarnTimer.start();
        notify(NotifyLevel::Error, QStringLiteral("文本注入失败"),
               QStringLiteral("无法输入到当前窗口，文字已复制到剪贴板，可手动粘贴"));
    });
    connect(m_workflow, &WorkflowManager::accessibilityDenied, this,
            [this]() { showPermissionNotice(PermissionNotice::Accessibility); });
    connect(m_workflow, &WorkflowManager::microphoneDenied, this,
            [this]() { showPermissionNotice(PermissionNotice::Microphone); });
    connect(m_recorderService, &AudioRecorderService::deviceLost, this, [this]() { stopDictation(); });

    connect(m_recorderService, &AudioRecorderService::levelUpdated, m_liveOverlay, &LiveOverlay::setLevel);
    connect(m_recorderService, &AudioRecorderService::spectrumUpdated, m_liveOverlay, &LiveOverlay::setSpectrumLevels);
    connect(m_recorderService, &AudioRecorderService::voiceStopped, m_liveOverlay, &LiveOverlay::onVoiceStopped);
    connect(m_recorderService, &AudioRecorderService::voiceStarted, m_liveOverlay, &LiveOverlay::onVoiceStarted);

    connect(m_liveCaption, &LiveCaptionPipeline::modelReady, this, [this](const QString&, bool ok) {
        // 每次开始录音都会重试装载，只提示一次，免得每次录音都弹窗
        if (!ok && !m_liveCaptionFailNotified) {
            m_liveCaptionFailNotified = true;
            notify(NotifyLevel::Warning, tr("实时字幕不可用"), tr("流式识别模型加载或解码失败，听写不受影响"));
        }
    });
    m_transcriptionService->setGlossaryProvider([this](const QString& source, const QString& stored) {
        return m_dictionaries->translationGlossary(source.isEmpty() ? LanguageCatalog::codeOf(currentLanguageKey()) : source,
                                                   languageCodeForStored(stored));
    });
    m_transcriptionService->setReplaceRulesProvider([this](const QString& language) {
        return m_dictionaries->buildRecognitionRules(language).replaceRules;
    });
    connect(m_sherpaInstaller, &SherpaInstaller::streamingModelReady, this, [this]() {
        m_liveCaption->forgetFailure();
        syncLiveCaption();
    });
    connect(m_sherpaManager, &LocalRecognizer::idleUnloaded, this, [this]() {
        m_liveCaption->unload();
    });

    connect(m_sherpaInstaller, &SherpaInstaller::loadModel,
        this, [this](const QString& repoId, bool success, const QString& msg) {
            if (success && !repoId.isEmpty()) {
                // 自动模式要两个模型：第一个下完时还加载不了，别报“加载成功”
                const AppConfig& cfg = ConfigManager::instance().config();
                if (cfg.autoLanguageActive()) {
                    const QStringList repos = recognitionRepos(cfg);
                    if (!std::all_of(repos.begin(), repos.end(), &SherpaInstaller::isInstalled)) return;
                    if (!repos.contains(repoId)) return;   // 装的是手动模式的模型，现在用不上
                }
                requestPreload();
                if (m_fileWidget->holdsLocalModel())
                    notify(NotifyLevel::Info, QStringLiteral("文件转录中，暂不切换模型"),
                           QStringLiteral("正在转录的文件仍用原来的模型，结束后再换成所选的"));
                else m_announceLoad = true;
            }
        });

    connect(m_liveOverlay, &LiveOverlay::pauseClicked, this, [this]() {
        if (m_workflow->state() == WorkflowState::Idle) return;   // 放大的悬浮窗停止听写后还留着
        m_workflow->togglePause();
        m_liveOverlay->setPaused(m_recorderService->isPaused());
    });

    connect(m_dictionaries, &DictionaryProfiles::rulesChanged, this, [this]() { applyDictionaryRules(true); });

    connect(ui->firewall_card, &FirewallCard::errorOccurred, this, [this](const QString& title, const QString& cause) {
        notify(NotifyLevel::Error, title, cause);
    });

    for (ModelComboBox* combo : { ui->ai_model_comb, ui->translate_model_comb }) {
        combo->setClient(m_ollamaClient);
        connect(combo, &ModelComboBox::modelInstalled, this, [this](const QString&) { requestModelList(); });
        connect(combo, &ModelComboBox::errorOccurred, this, [this](const QString& title, const QString& cause) {
            notify(NotifyLevel::Error, title, cause);
        });
    }
    connect(m_ollamaClient, &OllamaClient::serviceChecked, this, [this](bool running, const QString&) {
        // 远程地址连不上时既不该提示安装，也没法替用户启动
        const bool localDown = !running && OpenAiProvider::isLocalOllamaUrl(m_ollamaClient->baseUrl());
        const bool installed = localDown && isOllamaInstalled();
        m_ollamaMissing = localDown && !installed;
        m_ollamaStopped = installed;
        if (!localDown) m_ollamaStartChecks = 0;
        else if (m_ollamaStartChecks > 0) {
            if (--m_ollamaStartChecks > 0) QTimer::singleShot(1500, m_ollamaClient, &OllamaClient::checkService);
            else notify(NotifyLevel::Error, QStringLiteral("Ollama 未能启动"), QStringLiteral("等待超时，请手动启动 Ollama 后重试"));
        }
        updateConnectionButton();
        if (running) {
            m_dedicatedOllama->setCliPath(dedicatedOllamaCli());
            m_dedicatedOllama->purgeOrphanVariants(m_ollamaClient->baseUrl());
        }
        if (running && selectedAiEngine() == AiEngine::Ollama) requestModelList();
    });
    // 用户多半是去浏览器或安装程序里装完再切回来
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive && (m_ollamaMissing || m_ollamaStopped) && selectedAiEngine() == AiEngine::Ollama)
            m_ollamaClient->checkService();
    });
    connect(ui->api_url_edit, &QLineEdit::editingFinished, this, [this]() {
        m_ollamaClient->setBaseUrl(ui->api_url_edit->text());
        if (selectedAiEngine() == AiEngine::Ollama) m_ollamaClient->checkService();
        refreshOpenWebUiModels();
    });
    connect(ui->api_key_edit, &QLineEdit::editingFinished, this, [this]() { refreshOpenWebUiModels(); });
    const auto onPageShown = [this]() {
        if (ui->tabWidget->currentWidget() == ui->settings_tab && ui->settings_stack->currentWidget() == ui->ai_anhancement)
            refreshStaleModelList();
    };
    connect(ui->tabWidget, &QTabWidget::currentChanged, this, onPageShown);
    connect(ui->settings_stack, &QStackedWidget::currentChanged, this, onPageShown);
    setupSettingsMenu();
    connect(ui->allow_self_signed_checkbox, &QCheckBox::toggled, this, [this]() { refreshOpenWebUiModels(); });
    connect(ui->translate_model_comb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (m_loadingSettings || index < 0) return;
        AppConfig& cfg = ConfigManager::instance().config();
        const QString value = ui->translate_model_comb->itemData(index).toString();
        if (cfg.polish.current().translateModel == value) return;
        cfg.polish.editCurrent().translateModel = value;
        applySettings(0);
        updateAiEngineUi();
    });
    connect(m_termWidget, &TermWidget::errorOccurred, this, [this](const QString& title, const QString& cause) {
        NotifyLevel level = title.contains(tr("成功")) ? NotifyLevel::Success
                            : title.contains(tr("冲突")) ? NotifyLevel::Warning
                            : NotifyLevel::Error;
        notify(level, title, cause);
    });

    connect(ui->snippet_widget, &SnippetWidget::errorOccurred, this, [this](const QString& title, const QString& cause) {
        notify(title.contains(tr("成功")) ? NotifyLevel::Success : NotifyLevel::Error, title, cause);
    });
    connect(m_snippetPaster, &SnippetPaster::errorOccurred, this,
            [this](const QString& title, const QString& cause) { notify(NotifyLevel::Error, title, cause); });
    connect(m_snippetPaster, &SnippetPaster::accessibilityDenied, this, [this]() {
        showPermissionNotice(PermissionNotice::Accessibility, PermissionNotice::Source::Snippet);
    });
    connect(m_suggestBar, &SnippetSuggestBar::snippetClicked, m_snippetPaster, &SnippetPaster::paste);
    connect(m_suggestBar, &SnippetSuggestBar::visibilityChanged, m_liveOverlay, &LiveOverlay::setHideHeld);

    m_workflow->setInjectFilter([this](const QString& text) {
        if (m_panel && m_panel->isActiveWindow()) return true;

        // 绑定后连接意外断开也不注入前台，否则文字会打进别的软件；用户在横条菜单停止输出后才恢复
        if (m_docsBridge->holdsOutput()) {
            m_docsBridge->sendText(text);
            if (!m_docsBridge->isBound() && (!m_docsWarnTimer.isValid() || m_docsWarnTimer.elapsed() > 10000)) {
                m_docsWarnTimer.start();
                notify(NotifyLevel::Warning, QStringLiteral("Google 文档连接已断开"),
                       QStringLiteral("听写结果已暂存，重新绑定文档后会自动补写进去；不想等可以在横条右键菜单打开“Google 文档”点“停止输出”"));
            }
            return true;
        }
        if (!m_snippetStore->settings().voiceTrigger || !m_liveOverlay->isVisible()) return false;
        for (const SnippetItem* item : m_snippetStore->matchKeywords(text)) {
            if (!m_handledSnippetIds.contains(item->id) && SnippetSearchIndex::isExactKeyword(text, item->keyword))
                return true;
        }
        return false;
    });
    connect(ui->snippet_widget, &SnippetWidget::storeChanged, m_suggestBar, &SnippetSuggestBar::dismiss);
    connect(ui->snippet_widget, &SnippetWidget::searchPopupRequested, m_searchPopup, &SnippetSearchPopup::showPopup);

    auto applyPrefixTrigger = [this]() {
        const AppSettings& s = m_snippetStore->settings();
        m_prefixWatcher->setPrefixes(s.triggerPrefixes);
        m_prefixWatcher->setEnabled(s.enablePrefixTrigger);
    };
    applyPrefixTrigger();
    connect(ui->snippet_widget, &SnippetWidget::prefixTriggerChanged, this, applyPrefixTrigger);
    connect(m_prefixWatcher, &PrefixWatcher::prefixTyped, this, [this](const QString& prefix) {
        // 在本软件自己的窗口里打字（比如搜索框）不呼出，否则弹窗会盖在自己上面
        if (QApplication::activeWindow()) {
            LOG_DEBUG(QString("Prefix %1 ignored: typed inside the app window").arg(prefix));
            m_prefixWatcher->endQuery();
            return;
        }
        const bool erase = m_snippetStore->settings().autoDeletePrefix;
        m_searchPopup->showPopupAfterPrefix(erase ? static_cast<int>(prefix.size()) : 0);
    });
    // 弹窗不拿焦点，搜索词和导航键都由全局钩子转发
    connect(m_prefixWatcher, &PrefixWatcher::queryChanged, m_searchPopup, &SnippetSearchPopup::setQuery);
    connect(m_prefixWatcher, &PrefixWatcher::navKey, m_searchPopup, &SnippetSearchPopup::navigate);
    connect(m_searchPopup, &SnippetSearchPopup::closed, m_prefixWatcher, [this]() { m_prefixWatcher->endQuery(); });
    connect(m_suggestBar, &SnippetSuggestBar::closed, this,
            [this](const QStringList& ids) { m_handledSnippetIds.unite(QSet<QString>(ids.begin(), ids.end())); });
    connect(m_captionModel, &LiveCaptionModel::changed, this, [this]() {
        // 字幕关着时模型照常更新，但屏幕上看不到的字不该弹出话术建议
        if (!ConfigManager::instance().config().liveCaptionEnabled.load()) return;
        const QString text = m_captionModel->plainText();
        if (text.isEmpty()) m_handledSnippetIds.clear();
        updateSnippetSuggestions(text);
    });
    connect(m_workflow, &WorkflowManager::transcriptionResultReady, this,
            [this](const QString& text) { updateSnippetSuggestions(text); });

    connect(m_fileWidget, &FileTranscribeWidget::errorOccurred, this,
            [this](const QString& title, const QString& cause) { notify(NotifyLevel::Error, title, cause); });

}

void MainWin::updateCrashActivity()
{
    int activity = CrashHistory::Idle;
    if (m_workflow->state() != WorkflowState::Idle) activity |= CrashHistory::Dictating;
    if (m_listen && m_listen->isActive()) activity |= CrashHistory::Listening;
    AppLifecycle::setActivity(activity);
}

void MainWin::reportLastCrash()
{
    const auto crash = CrashHistory(AppPaths::dataDir()).takeUnreported();
    if (!crash) return;
    LOG_WARN(QString("Last run crashed at %1").arg(crash->time.toString(Qt::ISODate)));
    collectCrashReport(*crash, 0);

    // 不用 notify：重开后可能只有横条，主窗口里的提示条看不到；也不抢焦点，用户可能正在别处打字
    auto* box = new QMessageBox(QMessageBox::Warning, tr("ImeAudio closed unexpectedly"),
                                tr("ImeAudio quit unexpectedly and is open again."), QMessageBox::NoButton);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setAttribute(Qt::WA_ShowWithoutActivating);
    box->setWindowFlag(Qt::WindowStaysOnTopHint);
    box->setWindowModality(Qt::NonModal);
    const QString last = m_transcriptWidget->lastLineTime();
    QString detail = !last.isEmpty() ? tr("The transcript is restored up to the sentence at %1.").arg(last)
                                    : tr("There was no saved transcript to restore.");
    if (crash->activity != CrashHistory::Idle) {
        detail += QLatin1Char('\n') + tr("Recording has stopped. It does not resume by itself.");
        QPushButton* resume = box->addButton(tr("Resume Recording"), QMessageBox::AcceptRole);
        connect(resume, &QPushButton::clicked, this, [this, activity = crash->activity]() { resumeRecording(activity); });
    }
    box->setInformativeText(detail);
    box->setDefaultButton(box->addButton(tr("OK"), QMessageBox::RejectRole));
    connect(this, &QObject::destroyed, box, &QObject::deleteLater);
    box->show();
}

void MainWin::collectCrashReport(const CrashHistory::Crash& crash, int attempt)
{
    const CrashHistory history(AppPaths::dataDir());
    // 日志马上存：再写下去旧的部分会被轮换掉。系统的崩溃报告要过一会儿才写好，多等几次
    if (attempt == 0) history.saveLog(crash, AppPaths::logFile());
    static constexpr int kRetryMs[] = { 3000, 15000, 60000 };
    const bool saved = history.saveReport(crash, QDir::homePath() + QStringLiteral("/Library/Logs/DiagnosticReports"),
                                          QFileInfo(QCoreApplication::applicationFilePath()).fileName());
    ui->about_page->refreshCrashRecords();
    if (saved || attempt >= int(std::size(kRetryMs))) {
        if (!saved) LOG_WARN("No system crash report found for the last crash");
        return;
    }
    QTimer::singleShot(kRetryMs[attempt], this, [this, crash, attempt]() { collectCrashReport(crash, attempt + 1); });
}

void MainWin::resumeRecording(int activity)
{
    if ((activity & CrashHistory::Dictating) && m_workflow->state() == WorkflowState::Idle) startDictation();
    if ((activity & CrashHistory::Listening) && !m_listen->isActive() && !m_fileWidget->isBusy())
        m_listen->start(ConfigManager::instance().config(), m_transcriptWidget->listenDevice());
}

void MainWin::shutDown()
{
    LOG_INFO("Shutting down");
    // 已经要走了：这之后出什么错都不重开，拖太久就强行结束
    AppLifecycle::disarmReopen();
    AppLifecycle::limitExitTime(8000);

    // 1. 不再接收新操作
    m_mouseHook->stop();
    delete std::exchange(m_prefixWatcher, nullptr);
    for (QWidget* window : QApplication::topLevelWidgets()) window->hide();

    // 2. 先保存，再停别的：后面不管出什么问题，内容都已经在盘上
    m_transcriptWidget->flushSave();
    m_snippetStore->flush();
    if (!ConfigManager::instance().save()) LOG_ERROR("Save Configuration Failed");
    delete std::exchange(m_callScene, nullptr);   // 析构时还原系统麦克风

    // 3. 停后台任务和自己起的服务；引擎、翻译和下载程序在进程结束前一起结束
    delete std::exchange(m_dedicatedOllama, nullptr);
    Background::stopThreads(3000);
    AppLifecycle::killChildren();
    QDir(AppPaths::separatedDir()).removeRecursively();   // 人声和下载的视频属隐私，不留到下次启动
    QDir(AppPaths::linkDownloadsDir()).removeRecursively();
    LOG_INFO("Shut down");
}

MainWin::~MainWin() {
  Background::setFailureHandler({});
  // 先摘钩子：钩子线程的回调会排队到本对象，必须在对象析构前停掉线程
  m_mouseHook->stop();
  // 尽早结束专用翻译服务：后面的清理万一出错，也不会把它留在后台占着内存
  delete m_dedicatedOllama;
  m_dedicatedOllama = nullptr;
  delete m_holdBadge;
  // 悬浮窗没有父对象，要手动删；它挂着字幕模型和稿子模型，得排在两者之前
  disconnect(m_captionModel, nullptr, this, nullptr);
  delete m_liveOverlay;
  m_liveOverlay = nullptr;
  delete m_liveCaption;        // 连同字幕内容模型；流式引擎归录音服务
  m_liveCaption = nullptr;
  delete m_suggestBar;
  delete m_permissionNotice;
  delete m_searchPopup;
  delete m_panel;              // 连同稿子页、词典页和文件转录页；稿子控件析构时会把还没写盘的内容写掉
  delete m_controlBar;         // 面板是横条的子窗口，必须先删面板
  delete m_snippetStore;
  ConfigManager::instance().save();
  delete ui;
}

// 没命中时不主动收起：字幕被下一句清掉后，用户可能正要点按钮，由指令条自己的计时器收起。
void MainWin::updateSnippetSuggestions(const QString& spokenText) {
    if (!m_snippetStore->settings().voiceTrigger || !m_liveOverlay->isVisible()) return;

    QVector<SnippetSuggestBar::Suggestion> suggestions;
    for (const SnippetItem* item : m_snippetStore->matchKeywords(spokenText)) {
        if (m_handledSnippetIds.contains(item->id)) continue;
        const QString title = item->title;
        const QString text = item->text;
        suggestions.push_back({ item->id, title.isEmpty() ? text : title, text });
    }
    if (suggestions.isEmpty()) return;

    // 先定位再设内容：setSuggestions 里会 show，反过来第一帧会出现在上一次的位置
    placeSuggestBar();
    m_suggestBar->setSuggestions(suggestions);
}

void MainWin::placeSuggestBar()
{
    const QRectF card = m_liveOverlay->cardRect();
    const QPoint topLeft = m_liveOverlay->mapToGlobal(card.topLeft().toPoint());
    m_suggestBar->placeNear(QRect(topLeft, card.size().toSize()), m_liveOverlay->atTop());
}

void MainWin::syncLiveCaption()
{
    if (!m_liveCaption) return;
    const AppConfig& cfg = ConfigManager::instance().config();
    m_liveOverlay->setCaptionFontSize(cfg.liveCaptionFontSize);
    m_liveOverlay->setPlacement(QPointF(cfg.liveCaptionX, cfg.liveCaptionY));
    // 勾选框只管悬浮条上显不显示文字；流式模型装着就一直运行，断句要靠它
    m_liveOverlay->setCaptionModel(cfg.liveCaptionEnabled.load() ? m_captionModel : nullptr);

    const QString repoId = ModelRegistry::StreamingModelFor(AutoModeRules::captionLanguage(cfg));
    if (!repoId.isEmpty() && SherpaInstaller::isInstalled(repoId) && !m_sherpaInstaller->isInstalling(repoId)) {
        // 主模型优先：字幕最多用一半线程，且不超过 2
        m_liveCaption->load(repoId, std::clamp(cfg.sherpa.threads / 2, 1, 2));
    } else {
        m_liveCaption->unload();
        m_liveCaption->clear();
    }
}

void MainWin::changeEvent(QEvent* event)
{
    if (QEvent::LanguageChange == event->type()) {
        ui->retranslateUi(this);
        retranslateDynamicItems();
        setDictationIndicator(m_indicatorRecording);  
        refreshLanguageComboTexts();
        // 流程提示等按状态拼的文字要重拼；自建控件各自收到语言变化后才换文字，等它们都换完再按新文字算列宽
        QTimer::singleShot(0, this, [this]() {
            updateAiEngineUi();
            alignSettingsCards();
        });
    }
    else if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange) {
        refreshFormSwitchIcon();
    }
    else if (event->type() == QEvent::WindowStateChange) {
        if ((windowState() & Qt::WindowMinimized) && QSystemTrayIcon::isSystemTrayAvailable()) {
            hide();
            // 隐藏后必须清掉最小化标志：否则标志残留，之后被系统（macOS Dock 点击）直接 show 出来时
            // 窗口按「最小化」状态不曝光、内容不绘制，表现为白窗；托盘走 showNormal 会清标志所以正常
            setWindowState(windowState() & ~Qt::WindowMinimized);
        }
    }
    QMainWindow::changeEvent(event);
}


void MainWin::closeEvent(QCloseEvent* event)
{
    // 关窗口只隐藏不退出；没有托盘时隐藏就找不回来，改为切到横条
    if (QSystemTrayIcon::isSystemTrayAvailable()) {
        hide();
    } else {
        switchToBar();
    }
    event->ignore();
}


void MainWin::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!m_fittedToScreen) {
        m_fittedToScreen = true;
        // 推迟到下一轮事件循环：首次显示时下拉框和翻译已就绪，且标题栏装好后 frameGeometry 才准确
        QTimer::singleShot(0, this, &MainWin::fitToScreen);
    }
}

void MainWin::fitToScreen()
{
    QScreen* screen = this->screen();
    if (!screen) return;
    const QRect avail = screen->availableGeometry();
    const QSize frameExtra = frameGeometry().size() - size();

    LOG_DEBUG(QString("Window fit | avail=%1x%2 window=%3x%4 min=%5x%6 frame=%7x%8")
                  .arg(avail.width()).arg(avail.height())
                  .arg(width()).arg(height())
                  .arg(minimumSizeHint().width()).arg(minimumSizeHint().height())
                  .arg(frameExtra.width()).arg(frameExtra.height()));

    const int maxW = avail.width() - frameExtra.width();
    const int maxH = avail.height() - frameExtra.height();
    if (width() > maxW || height() > maxH) {
        resize(qMin(width(), maxW), qMin(height(), maxH));
    }

    QRect frame = frameGeometry();
    const int x = qBound(avail.left(), frame.left(), qMax(avail.left(), avail.right() - frame.width() + 1));
    const int y = qBound(avail.top(), frame.top(), qMax(avail.top(), avail.bottom() - frame.height() + 1));
    if (x != frame.left() || y != frame.top()) {
        move(x, y);
    }
}

void MainWin::onLocalModelActivated()
{
	AppConfig& config = ConfigManager::instance().config();
	config.sherpa.languageModel = currentLanguageKey();
	config.sherpa.localModelRepoId = ui->model_list_widget->currentModel();
	applySettings(0);

	QString repoId = ModelRegistry::FindByDisplayName(config.sherpa.languageModel,
		config.sherpa.localModelRepoId);
	if (repoId.isEmpty()) {
		LOG_ERROR("Model not found");
		return;
	}
	if (m_sherpaInstaller->isInstalling(repoId)) {
		LOG_INFO(QString("Model installing: %1").arg(repoId));
		notify(NotifyLevel::Info, tr("该模型正在安装...."));
		return;
	}

	LOG_DEBUG(QString("Download %1...").arg(repoId));
	m_sherpaInstaller->installModel(repoId);
	if (config.sherpa.useGpu) ensureGpuVariant(repoId);
}

bool MainWin::isRecognitionBusy() const
{
    const WorkflowState s = m_workflow->state();
    const bool dictating = s != WorkflowState::Idle && s != WorkflowState::Error;
    return dictating || m_fileWidget->isBusy() || m_sherpaManager->isBusy() || m_sherpaManager->pendingCount() > 0;
}

void MainWin::releaseRecognizersFor(const QStringList& repoIds)
{
    const auto affects = [&repoIds](const QString& loaded) {
        return !loaded.isEmpty() && (repoIds.isEmpty() || repoIds.contains(loaded));
    };
    const QStringList loaded = m_sherpaManager->loadedRepoIds();
    if (std::any_of(loaded.begin(), loaded.end(), affects)) {
        m_sherpaManager->unloadModel();
    }
    m_liveCaption->forgetFailure();
    if (affects(m_liveCaption->loadedRepoId())) {
        // 返回时模型文件已经可以删（Windows 上占用着会删除失败）
        m_liveCaption->unload(true);
        m_liveCaption->clear();
    }
    if (m_listen && affects(m_listen->streamingRepoId())) m_listen->releaseStreamingModel();
}

void MainWin::onModelUninstallRequested(const QString& repoId)
{
    if (isRecognitionBusy()) {
        notify(NotifyLevel::Error, QStringLiteral("识别中，暂不能卸载"), QStringLiteral("请等录音或转录结束后再卸载模型"));
        return;
    }

    QStringList repos{repoId};
    if (const ModelDescriptor* desc = ModelRegistry::Find(repoId); desc && !desc->gpuRepoId.isEmpty()) {
        repos << desc->gpuRepoId;
    }
    for (const QString& r : std::as_const(repos)) {
        if (m_sherpaInstaller->isInstalling(r)) {
            notify(NotifyLevel::Error, QStringLiteral("模型正在下载"), QStringLiteral("请先取消下载，再卸载该模型"));
            return;
        }
    }

    releaseRecognizersFor(repos);
    bool ok = true;
    for (const QString& r : std::as_const(repos)) {
        ok = m_sherpaInstaller->uninstallModel(r) && ok;
    }
    ui->model_list_widget->refreshInstalled();
    syncLiveCaption();   // 字幕模型若被一并删了，要把字幕引擎和覆盖层复位

    if (!ok) {
        notify(NotifyLevel::Error, QStringLiteral("模型卸载失败"), QStringLiteral("部分文件可能被占用，请关闭占用它的程序后重试"));
        return;
    }
    const AppConfig& cfg = ConfigManager::instance().config();
    if (recognitionRepos(cfg).contains(repoId)) {
        // 选中项保持不变，下次听写会因模型缺失而无法识别，所以明确提示一次
        notify(NotifyLevel::Warning, QStringLiteral("当前所选模型已卸载"), QStringLiteral("请重新下载，或换一个已安装的模型"));
    }
}

// useGpu 且 GPU 检测未结束时先不加载，等检测结果再加载，避免先按 CPU 加载又按 CUDA 重载
void MainWin::requestPreload()
{
    const AppConfig& cfg = ConfigManager::instance().config();
    const bool detectionDone = m_detectionTimedOut || m_gpuRuntime->detectionDone();
    if (GpuVariant::shouldWaitForGpuDetection(m_gpuRuntime->requestedGpu(), detectionDone)) {
        if (!m_preloadDeferred) LOG_INFO("Model load deferred until GPU detection finishes");
        m_preloadDeferred = true;
        if (!m_detectTimer) {
            m_detectTimer = new QTimer(this);
            m_detectTimer->setSingleShot(true);
            m_detectTimer->setInterval(kGpuDetectionWaitMs);
            connect(m_detectTimer, &QTimer::timeout, this, [this]() {
                m_detectionTimedOut = true;
                settleGpuDetection("detection timeout");
            });
        }
        if (!m_detectTimer->isActive()) m_detectTimer->start();
        return;
    }
    LOG_INFO(QString("Model load triggered by %1").arg(m_gpuRuntime->requestedGpu() ? "detection already finished" : "useGpu disabled"));
    m_workflow->preloadModel(cfg);
}

void MainWin::settleGpuDetection(const char* reason)
{
    if (m_detectTimer) m_detectTimer->stop();
    if (!m_preloadDeferred) return;
    m_preloadDeferred = false;
    LOG_INFO(QString("Model load triggered by %1").arg(reason));
    m_workflow->preloadModel(ConfigManager::instance().config());
}

void MainWin::onGpuDetectionFinished(bool ready)
{
    if (m_detectionTimedOut) {
        m_detectionTimedOut = false;
        if (ready) {
            LOG_INFO("Model load re-triggered by late GPU detection");
            m_workflow->preloadModel(ConfigManager::instance().config());
        }
        return;
    }
    settleGpuDetection("detection finished");
}

void MainWin::onComputeModeChanged(bool toGpu)
{
    AppConfig& cfg = ConfigManager::instance().config();
    const QString repoId = ModelRegistry::FindByDisplayName(cfg.sherpa.languageModel, cfg.sherpa.localModelRepoId);
    LOG_INFO(QString("Compute mode -> %1, selected model=%2").arg(toGpu ? "GPU" : "CPU", repoId));

    if (!toGpu && !m_autoGpuRepoId.isEmpty()) {
        LOG_INFO(QString("Cancel auto GPU download: %1").arg(m_autoGpuRepoId));
        m_sherpaInstaller->cancelInstall(m_autoGpuRepoId);
        m_autoGpuRepoId.clear();
    }
    if (repoId.isEmpty()) return;
    if (toGpu) ensureGpuVariant(repoId);
    m_workflow->preloadModel(cfg);
}

void MainWin::ensureGpuVariant(const QString& repoId)
{
    switch (ModelRegistry::GpuStateOf(repoId)) {
    case GpuVariant::GpuState::Unsupported:
        notify(NotifyLevel::Info, tr("当前模型不支持 GPU"), tr("继续使用 CPU 运行"));
        break;
    case GpuVariant::GpuState::Ready:
        break;
    case GpuVariant::GpuState::NotInstalled: {
        const QString gpuRepo = ModelRegistry::GpuVariantOf(repoId);
        if (m_sherpaInstaller->isInstalling(gpuRepo)) break;
        m_autoGpuRepoId = gpuRepo;
        const ModelDescriptor* d = ModelRegistry::Find(gpuRepo);
        const double gb = d ? d->approxSizeMb / 1000.0 : 0.0;
        LOG_INFO(QString("Auto download GPU variant %1 for %2").arg(gpuRepo, repoId));
        notify(NotifyLevel::Info, tr("正在下载 GPU 版"),
               tr("约 %1 GB，下载期间继续使用 CPU，完成后自动切换").arg(gb, 0, 'f', 1));
        m_sherpaInstaller->installModel(gpuRepo);
        break;
    }
    }
}

void MainWin::loadConfigToUI() {
    ConfigManager::instance().load();
    AppConfig& cfg = ConfigManager::instance().config();

    if (const auto legacy = FloatingWindow::loadPosition(QStringLiteral("LiveOverlay"))) {
        for (const QRect& area : FloatingWindow::availableScreens()) {
            if (!area.contains(*legacy)) continue;
            const bool wasAtTop = CaptionPlacement::atTop(QPointF(cfg.liveCaptionX, cfg.liveCaptionY));
            const QPointF p = CaptionPlacement::fromLegacyAnchor(area, wasAtTop, *legacy);
            cfg.liveCaptionX = p.x();
            cfg.liveCaptionY = p.y();
            break;
        }
        FloatingWindow::clearPosition(QStringLiteral("LiveOverlay"));
        ConfigManager::instance().save();
    }

    // 保存的字体不在列表里（本机没装，或手改过配置）时补一项：否则下拉框停在「默认」，
    // 再选「默认」不算改动，旧名字永远清不掉
    if (ui->ui_font_family_comb->findData(cfg.uiFontFamily) < 0) {
        ui->ui_font_family_comb->addItem(cfg.uiFontFamily, cfg.uiFontFamily);
        if (!QFontDatabase::hasFamily(cfg.uiFontFamily)) m_missingFontFamily = cfg.uiFontFamily;
        retranslateAppearanceItems();
    }

    m_loadingSettings = true;
    m_settings->loadAll();
    ui->caption_position_picker->setPlacement(QPointF(cfg.liveCaptionX, cfg.liveCaptionY));
    ui->shortcut_edit->setShortCut(cfg.hotkey);
    ui->mouse_hold_time->setValue(cfg.mouseHold.holdMs);
    // 复选框的 toggled 在载入时同样会触发，但初始即未选中时不会，这里显式同步一次子控件的可用状态
    for (QWidget* w : std::initializer_list<QWidget*>{ ui->label_mouse_hold_time, ui->mouse_hold_time }) w->setEnabled(cfg.mouseHold.enabled);
    ui->gpu_backend_widget->setComputeMode(cfg.sherpa.useGpu ? GpuBackendWidget::ComputeMode::CUDA : GpuBackendWidget::ComputeMode::CPU);
    cfg.sherpa.useGpu = m_gpuRuntime->requestedGpu();
    ui->model_list_widget->setGpuMode(cfg.sherpa.useGpu);
    const int index = ui->language_comb->findData(cfg.sherpa.languageModel);
    if (index != -1) {
        ui->language_comb->setCurrentIndex(index);
    } else if (!cfg.sherpa.languageModel.isEmpty()) {
        LOG_INFO(QString("Saved language %1 is no longer offered, switching to %2")
                     .arg(cfg.sherpa.languageModel, currentLanguageKey()));
        cfg.sherpa.languageModel = currentLanguageKey();
        cfg.sherpa.localModelRepoId.clear();
    }
    if (!cfg.sherpa.localModelRepoId.isEmpty() && !ui->model_list_widget->setCurrentModel(cfg.sherpa.localModelRepoId)) {
        LOG_INFO(QString("Saved model %1 is no longer offered for %2, switching to %3")
                     .arg(cfg.sherpa.localModelRepoId, cfg.sherpa.languageModel, ui->model_list_widget->currentModel()));
        cfg.sherpa.localModelRepoId = ui->model_list_widget->currentModel();
    }
    ui->ai_vocabulary_edit->setText(cfg.polish.vocab);
    applyDictionaryRules(false);
    rebuildTranslationLanguages();  
    m_workflow->setInjectEnabled(cfg.injectToForeground);
    m_loadingSettings = false;
    syncMouseHold();   // 载入期间控件改动不触发联动，这里按配置装一次钩子
    m_controlBar->setAlwaysOnTop(cfg.barAlwaysOnTop);
    m_panel->setAlwaysOnTop(cfg.barAlwaysOnTop);

    if (cfg.sherpa.languageModel.isEmpty() && !currentLanguageKey().isEmpty())
        cfg.sherpa.languageModel = currentLanguageKey();
    if (cfg.sherpa.localModelRepoId.isEmpty() && !ui->model_list_widget->currentModel().isEmpty())
        cfg.sherpa.localModelRepoId = ui->model_list_widget->currentModel();

    if (cfg.backend == AsrBackendKind::Sherpa) {
        QString repoId = ModelRegistry::FindByDisplayName(cfg.sherpa.languageModel,
                                                          cfg.sherpa.localModelRepoId);
        if (!repoId.isEmpty()) m_sherpaInstaller->installModel(repoId);
        // 上次停在自动模式：缺模型时不在启动时静默下载，开始录音会提示
        if (!repoId.isEmpty() || cfg.autoLanguageActive()) requestPreload();
    }
    updateLiveMode();   // 恢复的自动模式要换页面模式；翻译开关没变时不会有信号触发它

    updateAiEngineUi();
    m_ollamaClient->setBaseUrl(cfg.polish.current().url);
    rebuildTranslateModelCombo({});
    if (selectedAiEngine() == AiEngine::Ollama) m_ollamaClient->checkService();
    requestModelList();
}

AiEngine MainWin::selectedAiEngine() const {
    return static_cast<AiEngine>(ui->ai_engine_comb->currentIndex());
}

void MainWin::onAiEngineChosen(AiEngine engine) {
    PolishConfig& p = ConfigManager::instance().config().polish;
    p.engine = engine;
    if (engine == AiEngine::OpenWebUi && p.current().url.trimmed().isEmpty()) p.editCurrent().url = kOpenWebUiDefaultUrl;
    ui->api_url_edit->setText(p.current().url);   // setText 不发 editingFinished，不会触发绑定回写
    ui->api_key_edit->setText(p.current().key);
    {
        const QSignalBlocker block(ui->ai_model_comb);   // 清空不能触发绑定把 model 写成空
        ui->ai_model_comb->clear();
    }
    rebuildPolishModelCombo({}, false);
    rebuildTranslateModelCombo({});
    applySettings(0);
}

void MainWin::refreshOpenWebUiModels() {
    if (m_loadingSettings || selectedAiEngine() != AiEngine::OpenWebUi) return;
    QTimer::singleShot(0, this, [this]() { requestModelList(); });
}

void MainWin::refreshStaleModelList() {
    if (!m_modelListStale || m_loadingSettings) return;
    if (m_modelRetryTimer.isValid() && m_modelRetryTimer.elapsed() < 30 * 1000) return;
    m_modelRetryTimer.start();
    LOG_INFO("Retrying model list fetch after previous failure");
    requestModelList();
}

// 可编辑的模型框：输入过程中不逐字写配置（SettingsBinder 会跳过），输完（回车/离开焦点）再提交
void MainWin::commitTypedModel() {
    const QString typed = ui->ai_model_comb->currentText().trimmed();
    PolishConfig& polish = ConfigManager::instance().config().polish;
    if (typed.isEmpty() || typed == polish.current().model) return;
    LOG_INFO(QString("Model entered manually: %1").arg(typed));
    polish.editCurrent().model = typed;
    applySettings(0);
}

void MainWin::requestModelList() {
    const AiEngine engine = selectedAiEngine();
    if (!m_textPolishService->capabilities(engine).canFetchModels) return;

    TextPolishService::RequestParams params = TextPolishService::paramsFor(ConfigManager::instance().config().polish);
    params.aiEngine = engine;
    m_textPolishService->fetchModels(params);
}

static QStringList withOllamaCatalog(const QStringList& installed, OllamaPurpose purpose) {
    QStringList items = installed;
    for (const QString& name : ollamaCatalogNames(purpose)) {
        const bool has = std::any_of(installed.cbegin(), installed.cend(),
                                     [&name](const QString& m) { return OllamaClient::sameModel(m, name); });
        if (has) continue;
        items.prepend(name);
    }
    return items;
}

void MainWin::rebuildPolishModelCombo(const QStringList& installed, bool listed) {
    const bool ollama = selectedAiEngine() == AiEngine::Ollama;
    PolishConfig& polish = ConfigManager::instance().config().polish;
    const QString saved = polish.current().model;
    QStringList items = ollama ? withOllamaCatalog(installed, OllamaPurpose::Polish) : installed;
    // 翻译专用模型不会润色
    if (ollama) items.removeIf([](const QString& m) { return TextPolishPrompts::isTranslationModel(m); });
    // 服务没开、列表为空时保留已保存的模型，不能因为暂时连不上就把设置冲掉。
    // 非 Ollama 的服务端（Open WebUI 等）列表只含此刻在线的后端，模型暂时不在列表里也照样保留；
    // Ollama 列表就是本机已装的模型，不在列表里说明已删除，仍按原逻辑换成可用项
    QString unlisted;
    if ((!listed || !ollama) && !saved.isEmpty() && !items.contains(saved)
        && !(ollama && (saved.startsWith(QStringLiteral("gemini-"), Qt::CaseInsensitive)
                        || TextPolishPrompts::isTranslationModel(saved)))) {
        items << saved;
        if (!ollama) unlisted = saved;
    }
    {
        // 重建列表时不能让下拉框的改动信号把已保存的模型名冲掉
        const QSignalBlocker block(ui->ai_model_comb);
        ui->ai_model_comb->clear();
        ui->ai_model_comb->addItems(items);
        if (!unlisted.isEmpty()) {
            const int i = ui->ai_model_comb->findText(unlisted);
            ui->ai_model_comb->setItemData(i, ui->ai_model_comb->palette().color(QPalette::PlaceholderText), Qt::ForegroundRole);
            ui->ai_model_comb->setItemData(i, tr("Not in the server's model list right now"), Qt::ToolTipRole);
        }
        ui->ai_model_comb->setCurrentIndex(std::max(0, ui->ai_model_comb->findText(saved)));
    }
    if (!ui->ai_model_comb->currentText().isEmpty() && saved != ui->ai_model_comb->currentText()) {
        polish.editCurrent().model = ui->ai_model_comb->currentText();
        applySettings(0);
    }
}

void MainWin::rebuildTranslateModelCombo(const QStringList& models) {
    const bool ollama = selectedAiEngine() == AiEngine::Ollama;
    QString saved = ConfigManager::instance().config().polish.current().translateModel;
    QStringList items = ollama ? withOllamaCatalog(models, OllamaPurpose::Translate) : models;
    if (ollama) {
        // 2B 已不推荐，本机装着也不列出
        const auto retired = [](const QString& m) { return m.contains(QStringLiteral("Index-Translate-2B"), Qt::CaseInsensitive); };
        items.removeIf(retired);
        if (retired(saved)) saved.clear();
    }
    const QSignalBlocker blocker(ui->translate_model_comb);
    ui->translate_model_comb->clear();
    for (const QString& m : items) {
        ui->translate_model_comb->addItem(ollamaDisplayName(m), m);
    }
    if (!saved.isEmpty() && ui->translate_model_comb->findData(saved) < 0) {
        ui->translate_model_comb->addItem(ollamaDisplayName(saved), saved);
    }
    // 没选过翻译模型（旧配置为空 = 跟随润色）时沿用润色模型；不在列表里则挑翻译专用模型，再取第一项
    QString chosen = saved;
    if (chosen.isEmpty() && ui->translate_model_comb->count() > 0) {
        const QString polishModel = ConfigManager::instance().config().polish.current().model;
        int idx = ui->translate_model_comb->findData(polishModel);
        for (int i = 0; idx < 0 && i < ui->translate_model_comb->count(); ++i) {
            if (TextPolishPrompts::isTranslationModel(ui->translate_model_comb->itemData(i).toString())) idx = i;
        }
        chosen = ui->translate_model_comb->itemData(std::max(0, idx)).toString();
    }
    ui->translate_model_comb->setCurrentIndex(std::max(0, ui->translate_model_comb->findData(chosen)));
    if (!chosen.isEmpty() && chosen != saved) {
        ConfigManager::instance().config().polish.editCurrent().translateModel = chosen;
        applySettings(0);
    }
}

namespace {

// key 非空时作为 itemData 存进配置，不随界面语言变；风格和目标语言的 key 会写进提示词，保持中文值
struct ComboEntry {
    const char* label;
    const char* key;
};

const ComboEntry kBackendItems[] = {
    { QT_TRANSLATE_NOOP("MainWin", "Local (Sherpa)"), "" },
    { QT_TRANSLATE_NOOP("MainWin", "Gemini voice input"), "" },
    { QT_TRANSLATE_NOOP("MainWin", "Groq voice input"), "" },
    { QT_TRANSLATE_NOOP("MainWin", "Gladia voice input"), "" },
};

const ComboEntry kAiEngineItems[] = {
    { QT_TRANSLATE_NOOP("MainWin", "Google Gemini API"), "" },
    { QT_TRANSLATE_NOOP("MainWin", "Local / custom (OpenAI compatible)"), "" },
    { QT_TRANSLATE_NOOP("MainWin", "Ollama (local)"), "" },
    { QT_TRANSLATE_NOOP("MainWin", "Local model (offline translation)"), "" },
    { QT_TRANSLATE_NOOP("MainWin", "Open WebUI (translation only)"), "" },
};

const ComboEntry kStyleItems[] = {
    { QT_TRANSLATE_NOOP("MainWin", "Smart default"), "智慧预设" },
    { QT_TRANSLATE_NOOP("MainWin", "Business formal"), "商务正式" },
    { QT_TRANSLATE_NOOP("MainWin", "Casual spoken"), "日常口語" },
    { QT_TRANSLATE_NOOP("MainWin", "Concise"), "简洁扼要" },
    { QT_TRANSLATE_NOOP("MainWin", "Custom prompt"), "自订Prompt" },
};

// 首次调用添加条目，之后只更新显示文字（setItemText 不会触发 currentIndexChanged，不会误写配置）
template <size_t N>
void fillCombo(QComboBox* combo, const ComboEntry (&entries)[N]) {
    for (size_t i = 0; i < N; ++i) {
        const QString text = QCoreApplication::translate("MainWin", entries[i].label);
        if (int(i) < combo->count()) combo->setItemText(int(i), text);
        else combo->addItem(text, QString::fromUtf8(entries[i].key));
    }
}

} // namespace

void MainWin::openDocsSetup()
{
    if (!m_docsDialog) {
        m_docsDialog = new DocsSetupDialog(this);
        m_docsDialog->setBridge(m_docsBridge);
        connect(m_docsDialog, &DocsSetupDialog::errorOccurred, this,
                [this](const QString& title, const QString& cause) { notify(NotifyLevel::Error, title, cause); });
    }
    m_docsDialog->show();
    m_docsDialog->raise();
    m_docsDialog->activateWindow();
}

void MainWin::refreshDocsOutputUi()
{
    if (!m_docsBridge) return;
    const bool connected = m_docsBridge->isConnected();
    const bool bound = m_docsBridge->isBound();
    const bool lost = m_docsBridge->isLost();
    {
        const QSignalBlocker blocker(ui->docs_toggle_btn);
        ui->docs_toggle_btn->setChecked(m_docsBridge->holdsOutput());
    }

    QString status;
    if (bound) {
        const QString title = m_docsBridge->boundTitle();
        status = title.isEmpty() ? tr("Writing to Google Docs; typing into the foreground window is paused")
                                 : tr("Writing to \"%1\"; typing into the foreground window is paused").arg(title);
    } else if (lost) {
        status = tr("Disconnected: results are held until you bind a document again");
    } else if (connected) {
        status = tr("Extension connected. Click Google Docs to use the current Chrome tab");
    }
    // 状态不再占一行，放进悬停提示；安装入口在按钮右键菜单里，提示末尾写明
    QString tip = tr("Write the result into a Google Docs tab in Chrome. Lit = on");
    if (!status.isEmpty()) tip += QLatin1Char('\n') + status;
    tip += QLatin1Char('\n') + (connected ? tr("Right-click for extension setup") : tr("Right-click to install the Chrome extension"));
    ui->docs_toggle_btn->setToolTip(tip);
}

void MainWin::retranslateDynamicItems() {
    refreshDocsOutputUi();
    // AnimatedCheckBox 构造时固定 30x30，只能用 setLabelText 按文字宽度重设，.ui 里写文字会被裁掉
    ui->allow_self_signed_checkbox->setLabelText(tr("Allow local self-signed certificate"));
    if (m_formSwitchBtn) {
        m_formSwitchBtn->setText(tr("Compact mode"));
        m_formSwitchBtn->setToolTip(tr("Switch to the compact toolbar"));
    }
    if (m_pagesInSettings) {
        ui->tabWidget->setTabText(ui->tabWidget->indexOf(m_transcriptWidget), tr("Live Transcript"));
        ui->tabWidget->setTabText(ui->tabWidget->indexOf(m_fileWidget), tr("File Transcription"));
    }
    refreshSettingsTabText();
    fillCombo(ui->identification_backend_comb, kBackendItems);
    fillCombo(ui->ai_engine_comb, kAiEngineItems);
    fillCombo(ui->ai_style_comb, kStyleItems);
    rebuildTranslationLanguages();

    retranslateAppearanceItems();
}

namespace {

QString translationLanguageLabel(const QString& code) {
    if (code == QLatin1String("zh-Hans")) return QCoreApplication::translate("MainWin", "Simplified Chinese");
    if (code == QLatin1String("zh-Hant")) return QCoreApplication::translate("MainWin", "Traditional Chinese");
    const QString key = LanguageCatalog::keyOfCode(code);
    if (!key.isEmpty()) return LanguageCatalog::displayName(key);
    return QStringLiteral("%1 (%2)").arg(QLocale::languageToString(QLocale(code).language()), code);
}

QString plainLanguageLabel(const QString& code) {
    if (code == QLatin1String("zh-Hans")) return QCoreApplication::translate("MainWin", "Simplified Chinese");
    if (code == QLatin1String("zh-Hant")) return QCoreApplication::translate("MainWin", "Traditional Chinese");
    const QString key = LanguageCatalog::keyOfCode(code);
    if (!key.isEmpty()) return LanguageCatalog::plainName(key);
    return QLocale::languageToString(QLocale(code).language());
}

bool isCoreTranslationLanguage(const QString& code) {
    return !displayNameForLanguageCode(code).isEmpty();
}

} // namespace

QString MainWin::recognitionLanguageCode() const {
    return LanguageCatalog::codeOf(currentLanguageKey());
}

// 当前值在新列表里找不到时只是界面回退到第一项，不改写配置
void MainWin::rebuildTranslationLanguages() {
    if (!m_translationInstaller) return;
    const AppConfig& cfg = ConfigManager::instance().config();
    const bool local = selectedAiEngine() == AiEngine::Local;

    QStringList codes;
    if (local) {
        QSet<QString> langs;
        for (const QString& pair : m_translationInstaller->knownPairs()) {
            for (const QString& code : pair.split(QLatin1Char('>'))) langs.insert(code);
        }
        for (const QString& core : QStringList{ "en", "zh-Hans", "zh-Hant", "ja", "ko" }) {
            if (langs.remove(core)) codes << core;
        }
        QStringList rest = langs.values();
        std::sort(rest.begin(), rest.end(), [](const QString& a, const QString& b) {
            return translationLanguageLabel(a).localeAwareCompare(translationLanguageLabel(b)) < 0;
        });
        codes += rest;
    }

    {
        const QSignalBlocker blocker(ui->translate_language_comb);
        ui->translate_language_comb->clear();
        if (local) {
            for (const QString& code : codes) {
                const QString text = translationLanguageLabel(code);
                // 核心五种沿用中文名作为键，和云端引擎的配置值通用；其余直接存语言代码
                const QString core = displayNameForLanguageCode(code);
                ui->translate_language_comb->addItem(text, core.isEmpty() ? code : core);
                if (!isCoreTranslationLanguage(code)) {
                    ui->translate_language_comb->setItemData(ui->translate_language_comb->count() - 1,
                                                             tr("Quality not evaluated"), Qt::ToolTipRole);
                }
            }
        }
        else {
            for (const CloudTargetLanguage& l : cloudTargetLanguages()) {
                ui->translate_language_comb->addItem(QCoreApplication::translate("MainWin", l.label),
                                                     QString::fromUtf8(l.zhName));
            }
        }
        QString storedKey = promptNameForStored(cfg.polish.targetLang);
        if (local) {
            const QString code = languageCodeForStored(cfg.polish.targetLang);
            const QString core = displayNameForLanguageCode(code);
            storedKey = core.isEmpty() ? code : core;
        }
        const int saved = ui->translate_language_comb->findData(storedKey);
        ui->translate_language_comb->setCurrentIndex(saved >= 0 ? saved : 0);
    }

    refreshTranscriptLanguages();
}

void MainWin::applyDictionaryRules(bool full) {
    const auto rules = m_dictionaries->buildRecognitionRules(LanguageCatalog::codeOf(currentLanguageKey()));
    AppConfig& appConfig = ConfigManager::instance().config();
    appConfig.replaceRules = rules.replaceRules;
    appConfig.polish.vocab = rules.aiVocab;
    m_transcriptionService->setHotwordEntries(rules.hotwordEntries);
    ui->ai_vocabulary_edit->setText(appConfig.polish.vocab);
    // 热词不存配置文件，启动时（full=false）也要生成
    QString hotwords;
    for (const QString& w : rules.hotwords) hotwords += w + '\n';
    appConfig.sherpa.hotwords = hotwords;
    if (full) ConfigManager::instance().save();
}

void MainWin::refreshTranscriptLanguages() {
    if (!m_transcriptWidget) return;
    m_transcriptWidget->setTranslationEnabled(ui->translate_enabled_checkbox->isChecked());
    const AppConfig& config = ConfigManager::instance().config();
    m_transcriptWidget->setAutoLanguage(config.autoLanguageActive() ? config.sherpa.autoLanguage : QString());
    const bool local = selectedAiEngine() == AiEngine::Local;
    auto targetText = [local](const QString& text, const QString& key) {
        return local ? plainLanguageLabel(languageCodeForStored(key)) : text;
    };

    QList<LiveTranscriptWidget::LanguageChoice> sources;
    for (int i = 0; i < ui->language_comb->count(); ++i) {
        const QString key = ui->language_comb->itemData(i).toString();
        sources.append({ LanguageCatalog::plainName(key), key });
    }
    const QString sourceKey = currentLanguageKey();
    m_transcriptWidget->setSourceChoices(sources, sourceKey);

    QList<LiveTranscriptWidget::LanguageChoice> targets;
    for (int i = 0; i < ui->translate_language_comb->count(); ++i) {
        const QString key = ui->translate_language_comb->itemData(i).toString();
        targets.append({ targetText(ui->translate_language_comb->itemText(i), key), key });
    }
    const QString targetKey = ui->translate_language_comb->currentData().toString();
    m_transcriptWidget->setTargetChoices(targets, targetKey);
    m_transcriptWidget->setLanguagePair(LanguageCatalog::plainName(sourceKey),
                                        targetText(ui->translate_language_comb->currentText(), targetKey));
}

void MainWin::setupListenChannel() {
    m_listen = new ListenChannel(m_networkManager, m_textPolishService, m_translationService, this);
    connect(m_listen, &ListenChannel::pending, m_transcriptWidget, &LiveTranscriptWidget::appendListenPending);
    connect(m_listen, &ListenChannel::translated, m_transcriptWidget, &LiveTranscriptWidget::completeListenPending);
    connect(m_listen, &ListenChannel::resultReady, m_transcriptWidget, &LiveTranscriptWidget::appendListenResult);
    connect(m_listen, &ListenChannel::microphoneDenied, this,
            [this]() { showPermissionNotice(PermissionNotice::Microphone); });
    connect(m_listen, &ListenChannel::errorOccurred, this,
            [this](const QString& title, const QString& cause) { notify(NotifyLevel::Error, title, cause); });
    connect(m_listen, &ListenChannel::activeChanged, this, [this](bool active) {
        updateCrashActivity();
        m_transcriptWidget->setRecording(active || m_workflow->state() != WorkflowState::Idle);
    });

    const auto fillDevices = [this]() {
        QStringList names;
        QString preferred;
        for (const QAudioDevice& d : QMediaDevices::audioInputs()) {
            names << d.description();
            if (preferred.isEmpty() && d.description().startsWith(QLatin1String("Voicemeeter Out B"))) preferred = d.description();
        }
        const QSettings s(ConfigManager::configFilePath(), QSettings::IniFormat);
        m_transcriptWidget->setListenDevices(names, s.value("liveTranscript/listenDevice", preferred).toString());
    };
    fillDevices();
    m_transcriptWidget->setCaptionModels(m_captionModel, m_listen->captionModel());
    connect(new QMediaDevices(this), &QMediaDevices::audioInputsChanged, this, fillDevices);
    connect(m_transcriptWidget, &LiveTranscriptWidget::listenDeviceChosen, this, [this](const QString& device) {
        m_listen->stop();
        QSettings(ConfigManager::configFilePath(), QSettings::IniFormat).setValue("liveTranscript/listenDevice", device);
        // 自动模式录的就是这个设备，正在录的话停下重开。已经在收尾就不用管：
        // 要么用户按了停止，要么有别的切换在等，它重开时自然用新设备
        if (ConfigManager::instance().config().autoLanguageActive()
            && m_workflow->state() != WorkflowState::Idle && !m_dictationStopping) runWhenIdle([]() {});
    });

    connect(ui->translate_enabled_checkbox, &QCheckBox::toggled, this, &MainWin::updateLiveMode);
    connect(ui->voice_card, &VoiceOutputCard::activeChanged, this, &MainWin::updateLiveMode);
    // 语言变了，通道里加载的模型和翻译方向都作废
    for (QComboBox* combo : { static_cast<QComboBox*>(ui->language_comb), static_cast<QComboBox*>(ui->translate_language_comb) })
        connect(combo, &QComboBox::currentIndexChanged, m_listen, &ListenChannel::stop);
    updateLiveMode();
}

void MainWin::updateLiveMode() {
    using Mode = LiveTranscriptWidget::Mode;
    // 自动模式每句都有译文、只录一路，按一栏带译文显示
    const Mode mode = ConfigManager::instance().config().autoLanguageActive() ? Mode::ListenOnly
                    : !ui->translate_enabled_checkbox->isChecked() ? Mode::Single
                    : ui->voice_card->isActive() ? Mode::Dual : Mode::ListenOnly;
    if (mode != m_transcriptWidget->mode()) {
        m_listen->stop();
        m_transcriptWidget->setMode(mode);
    }
    m_liveOverlay->setHistoryModel(m_transcriptWidget->activeModel());
}

void MainWin::startLive() {
    using Mode = LiveTranscriptWidget::Mode;
    const Mode mode = m_transcriptWidget->mode();
    const AppConfig& config = ConfigManager::instance().config();
    const QString device = m_transcriptWidget->listenDevice();
    // 自动模式两种语言走同一路录音，不开听对方通道；录哪个设备在 startDictation 里定
    if (config.autoLanguageActive()) {
        startDictation();
        return;
    }
    if (mode == Mode::ListenOnly) {
        // 没选收对方声音的设备，或选的就是录音设备（比如直接录虚拟声卡）：按听写来，用我的识别语言，结果照样上页面。
        // 录音设备是「系统默认」时不去猜它此刻是哪一个：明确选了听对方的设备，就按对方的语言识别
        if (device.isEmpty() || device == config.audio.deviceName) {
            startDictation();
            return;
        }
    } else if (!startDictation() || mode == Mode::Single) {
        return;
    }
    if (m_fileWidget->isBusy()) return;
    m_listen->start(config, device);
}

void MainWin::stopLive() {
    m_listen->stop();
    if (m_workflow->state() != WorkflowState::Idle) stopDictation();
}

void MainWin::swapRecognitionAndTarget() {
    const QString targetCode = languageCodeForStored(ui->translate_language_comb->currentData().toString());
    const QString recCode = targetCode.startsWith(QLatin1String("zh-")) ? QStringLiteral("zh") : targetCode;
    const QString newKey = LanguageCatalog::keyOfCode(recCode);
    const int recIndex = newKey.isEmpty() ? -1 : ui->language_comb->findData(newKey);
    if (recIndex < 0) {
        notify(NotifyLevel::Warning, QStringLiteral("无法交换"),
               QStringLiteral("本地识别暂不支持目标语言「%1」").arg(ui->translate_language_comb->currentText()));
        return;
    }
    if (recIndex == ui->language_comb->currentIndex()) return;

    const QString oldSource = resolveSourceCode(QStringLiteral("auto"), recognitionLanguageCode());
    const bool local = selectedAiEngine() == AiEngine::Local;
    const QString core = displayNameForLanguageCode(oldSource);
    const QString key = local ? (core.isEmpty() ? oldSource : core) : promptNameForStored(oldSource);
    runWhenIdle([this, recIndex, key]() {
        const int targetIndex = ui->translate_language_comb->findData(key);
        if (targetIndex >= 0) ui->translate_language_comb->setCurrentIndex(targetIndex);
        ui->language_comb->setCurrentIndex(recIndex);
        onLocalModelActivated();
    });
}

void MainWin::runWhenIdle(const std::function<void()>& apply, bool resume) {
    if (m_workflow->state() == WorkflowState::Idle) {
        apply();
        return;
    }
    // 不能只看是不是 Stopping：停止时交出的最后一段还在识别，状态会再走一遍识别、翻译
    m_pendingSwitch.request(apply, m_dictationStopping, resume);
    haltDictation();
}

void MainWin::resumeDictationAfterSwitch() {
    const AppConfig& cfg = ConfigManager::instance().config();
    const QStringList repos = recognitionRepos(cfg);
    const bool ready = std::all_of(repos.begin(), repos.end(), [this](const QString& repoId) {
        return !repoId.isEmpty() && SherpaInstaller::isInstalled(repoId) && !m_sherpaInstaller->isInstalling(repoId);
    });
    if (ready) {
        startDictation();
        return;
    }
    notify(NotifyLevel::Info, QStringLiteral("已停止听写"), QStringLiteral("新语言的模型下载完成后，请重新开始听写"));
}

bool MainWin::autoLanguageBlocked(const AppConfig& config) {
    QString cause = AutoModeRules::blocker(
        config, m_textPolishService->capabilities(config.polish.engine).canTranslate);
    if (cause.isEmpty() && m_callScene->scene() != CallScene::Daily)
        cause = QStringLiteral("通话场景需要朗读译文，请先切回日常场景");
    if (cause.isEmpty()) return false;
    LOG_WARN("Auto language is not usable with the current recognition / translation settings");
    notify(NotifyLevel::Warning, QStringLiteral("无法使用自动识别语言"), cause);
    return true;
}

void MainWin::chooseAutoLanguage(const QString& pair) {
    AppConfig& cfg = ConfigManager::instance().config();
    if (autoLanguageBlocked(cfg)) return;

    // 只下载缺的；下载可能有几百 MB，先问
    QStringList missing;
    int sizeMb = 0;
    bool installing = false;
    for (const QString& repoId : AutoLanguage::modelsFor(pair)) {
        if (m_sherpaInstaller->isInstalling(repoId)) {
            installing = true;
        } else if (!SherpaInstaller::isInstalled(repoId)) {
            missing << repoId;
            sizeMb += AutoLanguage::downloadSizeMb(repoId);
        }
    }
    if (pair == cfg.sherpa.autoLanguage && missing.isEmpty() && !m_pendingSwitch.pending()) {
        if (installing) notify(NotifyLevel::Info, tr("该模型正在安装...."));
        return;
    }
    if (!missing.isEmpty()
        && QMessageBox::question(m_transcriptWidget->window(), tr("Download Models"),
                                 tr("Automatic language needs %1 more recognition model(s), about %2 MB. Download now?")
                                     .arg(missing.size()).arg(sizeMb),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) != QMessageBox::Yes) return;

    runWhenIdle([this, pair, missing, installing]() {
        // 等最后几句的时候可能进了通话场景、换了翻译引擎
        if (autoLanguageBlocked(ConfigManager::instance().config())) return;
        // 先记下组合再下载：下载完成的回调按自动模式处理，不会去动手动选的语言和模型
        setAutoLanguage(pair);
        for (const QString& repoId : missing) m_sherpaInstaller->installModel(repoId);
        if (missing.isEmpty() && installing) notify(NotifyLevel::Info, tr("该模型正在安装...."));
    });
}

void MainWin::setAutoLanguage(const QString& pair, bool preload) {
    AppConfig& cfg = ConfigManager::instance().config();
    LOG_INFO(QString("Auto language -> '%1'").arg(pair));
    cfg.sherpa.autoLanguage = pair;
    if (!ConfigManager::instance().save()) LOG_ERROR("Save Configuration Failed");
    m_listen->stop();
    refreshTranscriptLanguages();
    refreshAutoDownloadProgress();
    updateLiveMode();
    syncLiveCaption();
    m_workflow->applyRecorderConfig();   // 断句静音时长和是否逐句断句都变了
    if (preload && cfg.backend == AsrBackendKind::Sherpa) requestPreload();
}

void MainWin::refreshAutoDownloadProgress() {
    // 设置页的模型列表按手动语言显示，看不到自动模式的模型，进度放在实时转录页的语言按钮上
    const AppConfig& cfg = ConfigManager::instance().config();
    QList<AutoModeRules::Download> downloads;
    bool anyRunning = false;
    if (cfg.autoLanguageActive()) {
        for (const QString& repoId : recognitionRepos(cfg)) {
            const auto info = m_downloadTracker->info(repoId);
            const bool running = info.state == ModelDownloadTracker::State::Downloading
                              || info.state == ModelDownloadTracker::State::Extracting;
            if (running) m_autoDownloads.insert(repoId);
            // 这一批里先下完的按 100% 算，不然总进度会倒退；早就装好的不算进来
            else if (!m_autoDownloads.contains(repoId) || !SherpaInstaller::isInstalled(repoId)) continue;
            anyRunning |= running;
            downloads << AutoModeRules::Download{ AutoLanguage::downloadSizeMb(repoId), running ? info.percent : 100 };
        }
    }
    if (!anyRunning) {
        m_autoDownloads.clear();
        downloads.clear();
    }
    m_transcriptWidget->setAutoDownloadProgress(AutoModeRules::downloadPercent(downloads));
}

void MainWin::leaveAutoLanguage(const QString& why) {
    if (ConfigManager::instance().config().sherpa.autoLanguage.isEmpty()) return;
    // 翻译引擎在录音时也能改；断句方式不能半路换，所以先停下再退出
    runWhenIdle([this, why]() {
        setAutoLanguage({}, false);
        notify(NotifyLevel::Info, QStringLiteral("已退出自动识别语言"), why);
        // 调用处可能还没把别的设置写进配置，下一轮事件循环再预加载，顺带释放自动模式的模型
        QTimer::singleShot(0, this, [this]() {
            const AppConfig& cfg = ConfigManager::instance().config();
            if (cfg.backend == AsrBackendKind::Sherpa && m_workflow->state() == WorkflowState::Idle) requestPreload();
        });
    }, false);
}

TranslationRoute MainWin::currentTranslationRoute() const {
    const QString from = resolveSourceCode({}, recognitionLanguageCode());
    const QString to = languageCodeForStored(ui->translate_language_comb->currentData().toString());
    return planRoute(from, to, m_translationInstaller->knownPairs());
}

ModelComboBox::Badge MainWin::translationBadge(const QString& key) const {
    using State = ModelComboBox::Badge::State;
    if (selectedAiEngine() != AiEngine::Local || !m_translationInstaller) return {};
    const TranslationRoute route = planRoute(resolveSourceCode({}, recognitionLanguageCode()),
                                             languageCodeForStored(key), m_translationInstaller->knownPairs());
    if (route.kind != RouteKind::Direct && route.kind != RouteKind::Pivot) return {};
    if (m_translationInstaller->isRouteInstalled(route)) return { State::Installed, {} };
    for (const TranslationHop& hop : route.hops) {
        if (!m_translationInstaller->isInstalling(hop.from, hop.to)) continue;
        return { State::Busy, key == ui->translate_language_comb->currentData().toString()
            ? QStringLiteral("%1%").arg(m_translateProgress.percent()) : QString() };
    }
    return { State::Missing, QStringLiteral("%1 MB").arg(m_translationInstaller->bytesToDownload(route) / 1048576.0, 0, 'f', 0) };
}

// 朗读的是译文时用目标语言的音色，否则读的是听写原文，用识别语言
void MainWin::updateVoiceLanguage() {
    ui->voice_card->setVoiceLanguage(ui->translate_enabled_checkbox->isChecked()
        ? languageCodeForStored(ui->translate_language_comb->currentData().toString())
        : recognitionLanguageCode());
}

void MainWin::updateTranslationUi() {
    if (!m_translationInstaller) return;
    const bool local = selectedAiEngine() == AiEngine::Local;
    const bool transOn = ui->translate_enabled_checkbox->isChecked();
    updateVoiceLanguage();

    const QString from = resolveSourceCode({}, recognitionLanguageCode());
    const TranslationRoute route = currentTranslationRoute();

    QString status;
    bool canDownload = false;
    bool installing = false;
    if (route.kind == RouteKind::Same) {
        status = tr("Source and target are the same language");
    }
    else if (route.kind == RouteKind::Unsupported) {
        status = from.isEmpty() ? tr("Cannot detect the source language; choose a recognition language")
                                : tr("This language pair is not supported");
    }
    else if (m_translationInstaller->isRouteInstalled(route)) {
        status = tr("Model ready");
    }
    else {
        for (const TranslationHop& hop : route.hops) installing |= m_translationInstaller->isInstalling(hop.from, hop.to);
        if (installing) {
            const QString line = m_translateProgress.line();
            status = line.isEmpty() ? tr("Downloading model...") : tr("Downloading model...") + QStringLiteral(" · ") + line;
        }
        else {
            const double mb = m_translationInstaller->bytesToDownload(route) / 1048576.0;
            status = tr("Model download required: %1 MB").arg(mb, 0, 'f', 0);
            canDownload = true;
        }
    }

    ui->translate_model_status_label->setText(status);
    ui->translate_progress_bar->setVisible(local && installing);

    // 已就绪 / 待下载由目标语言下拉框右侧的图标表示，这里只留需要用文字说明的情况
    ui->translate_model_status_label->setVisible(local && !canDownload
        && !(route.kind != RouteKind::Same && m_translationInstaller->isRouteInstalled(route)));
    ui->translate_language_comb->refreshBadges();
    refreshTranscriptLanguages();
}

void MainWin::placeModelRow(bool inPolishCard) {
    if (m_modelRowInPolishCard == inPolishCard) return;
    m_modelRowInPolishCard = inPolishCard;
    // addWidget 会自动改父控件，信号连接和 SettingsBinder 绑定不受影响
    auto* from = inPolishCard ? static_cast<QGridLayout*>(ui->ai_service_card_layout)
                              : static_cast<QGridLayout*>(ui->polish_card_layout);
    auto* to = inPolishCard ? static_cast<QGridLayout*>(ui->polish_card_layout)
                            : static_cast<QGridLayout*>(ui->ai_service_card_layout);
    from->removeWidget(ui->label_14);
    from->removeWidget(ui->ai_model_row);
    const int row = inPolishCard ? 1 : 0;
    to->addWidget(ui->label_14, row, 2);
    to->addWidget(ui->ai_model_row, row, 3);
}

void MainWin::placeUrlRow(bool alone) {
    if (m_urlRowAlone == alone) return;
    m_urlRowAlone = alone;
    auto* grid = static_cast<QGridLayout*>(ui->ai_service_card_layout);
    grid->removeWidget(ui->label_16);
    grid->removeWidget(ui->api_url_edit);
    if (alone) {
        grid->addWidget(ui->label_16, 1, 0);
        grid->addWidget(ui->api_url_edit, 1, 1, 1, 4);
    } else {
        grid->addWidget(ui->label_16, 1, 2);
        grid->addWidget(ui->api_url_edit, 1, 3, 1, 2);
    }
}

void MainWin::updateConnectionButton() {
    const AiEngine engine = selectedAiEngine();
    const bool install = engine == AiEngine::Ollama && m_ollamaMissing;
    const bool stopped = engine == AiEngine::Ollama && m_ollamaStopped;
    const bool starting = stopped && m_ollamaStartChecks > 0;
    QString text = tr("Check Connection"), tip;
    if (install) {
        text = tr("Install Ollama");
        tip = tr("Ollama not detected. Click to open the download page.");
    } else if (starting) {
        text = tr("Starting Ollama...");
    } else if (stopped) {
        text = tr("Open Ollama");
        tip = tr("Ollama is installed but not running. Click to start it.");
    }
    ui->check_connection_btn->setText(text);
    ui->check_connection_btn->setToolTip(tip);
    ui->check_connection_btn->setEnabled(!starting && (install || stopped || m_textPolishService->capabilities(engine).canTest));
}

void MainWin::updateAiEngineUi() {
    const AiEngine engine = selectedAiEngine();
    const bool local = engine == AiEngine::Local;
    const bool openWebUi = engine == AiEngine::OpenWebUi;
    const bool translationOnly = local || openWebUi;
    const bool polishOn = !translationOnly && ui->enable_enhancement_checkbox->isChecked();
    const bool transOn = ui->translate_enabled_checkbox->isChecked();
    const auto caps = m_textPolishService->capabilities(engine);

    // 本地翻译后端接入前，这一项只会跳过翻译；灰显避免用户以为能用
    if (auto* model = qobject_cast<QStandardItemModel*>(ui->ai_engine_comb->model())) {
        if (QStandardItem* item = model->item(static_cast<int>(AiEngine::Local))) {
            const bool available = m_translationService->hasBackend();
            item->setEnabled(available);
            item->setToolTip(available ? QString() : tr("Not available in this version yet"));
        }
    }

    const auto setEnabled = [](const QList<QWidget*>& widgets, bool on) {
        for (QWidget* w : widgets) w->setEnabled(on);
    };
    const auto setVisible = [](const QList<QWidget*>& widgets, bool on) {
        for (QWidget* w : widgets) w->setVisible(on);
    };

    setVisible({ ui->label_16, ui->api_url_edit, ui->label_14, ui->ai_model_row, ui->check_connection_btn }, !local);
    const bool ollama = engine == AiEngine::Ollama;
    setVisible({ ui->label_13, ui->api_key_edit }, !local && !ollama);
    ui->api_url_edit->setPlaceholderText(ollama ? tr("Leave empty to use the default (http://localhost:11434)")
                                         : openWebUi ? tr("Open WebUI address, e.g. https://127.0.0.1:8081")
                                         : engine == AiEngine::Gemini ? tr("Leave empty to use the default (https://generativelanguage.googleapis.com/v1beta/models/)")
                                                     : QString());
    ui->allow_self_signed_checkbox->setVisible(openWebUi);
    setEnabled({ ui->ai_model_comb, ui->label_14 }, caps.canFetchModels);
    // 列表拉不到时可以直接填模型名；Ollama 的模型来自本机安装/目录，不手填
    const bool typedModel = caps.canFetchModels && !ollama;
    if (ui->ai_model_comb->isEditable() != typedModel) {
        const QSignalBlocker block(ui->ai_model_comb);
        const QString keep = ui->ai_model_comb->currentText();
        ui->ai_model_comb->setEditable(typedModel);
        if (typedModel) {
            ui->ai_model_comb->setInsertPolicy(QComboBox::NoInsert);
            ui->ai_model_comb->lineEdit()->setPlaceholderText(tr("Model name"));
            connect(ui->ai_model_comb->lineEdit(), &QLineEdit::editingFinished, this, &MainWin::commitTypedModel,
                    Qt::UniqueConnection);
            ui->ai_model_comb->setEditText(keep);
        }
    }
    updateConnectionButton();
    // 润色模型只有一个控件：Ollama 时挪进润色卡片，其余在连接卡片里
    placeModelRow(ollama);
    placeUrlRow(ollama);
    ui->ai_model_comb->setActive(ollama);
    ui->translate_model_comb->setActive(ollama);
    const bool modelBeside = engine == AiEngine::OpenAi || ollama;
    setVisible({ ui->translate_model_label, ui->translate_model_comb }, modelBeside);
    ui->translate_card_layout->removeWidget(ui->translate_language_comb);
    ui->translate_card_layout->addWidget(ui->translate_language_comb, 1, 1, 1, modelBeside ? 1 : 3);

    ui->polish_card->setVisible(!translationOnly);
    const bool customStyle = ui->ai_style_comb->currentData().toString() == QStringLiteral("自订Prompt");
    setVisible({ ui->label_17, ui->custom_commands_edit }, customStyle);
    setEnabled({ ui->ai_style_comb, ui->custom_commands_edit, ui->ai_vocabulary_edit,
                 ui->label_18, ui->label_17, ui->label_20 }, polishOn && caps.canPolish);

    setEnabled({ ui->translate_language_comb, ui->label_19, ui->translate_model_label, ui->translate_model_comb }, transOn);
    ui->translate_hint_label->clear();
    ui->translate_hint_label->setVisible(false);

    updateTranslationUi();

    QStringList steps{ tr("Recognition") };
    if (polishOn) steps << tr("Polishing");
    if (transOn) steps << tr("Translation");
    steps << tr("Output");
    ui->pipeline_hint_label->setText(steps.join(QStringLiteral("  →  ")));
    ui->pipeline_hint_label->setVisible(steps.size() > 2);

    if (m_controlBar) {
        m_controlBar->toggleButton(ControlBar::Toggle::Enhance)->setEnabled(!translationOnly);
        m_controlBar->setToggleHint(ControlBar::Toggle::Enhance,
                                    local ? tr("Not available with the local translation engine")
                                    : openWebUi ? tr("Not available with the Open WebUI engine") : QString());
        m_controlBar->setToggleHint(ControlBar::Toggle::Translate, QString());
    }
}

// Fusion 默认调色板随系统深浅色，不设的话系统深色时白色主题弹窗会是深底深字
static QPalette themePalette(LiveOverlay::Theme theme) {
    struct Colors { QColor window, base, text, button, midlight, mid, highlight, disabledText, link; };
    Colors c;
    switch (theme) {
    case LiveOverlay::Theme::Dark:
        c = { QColor(53, 53, 53), QColor(42, 42, 42), QColor(220, 220, 220), QColor(42, 42, 42),
              QColor(80, 80, 80), QColor(90, 90, 90), QColor(91, 155, 248), QColor(120, 120, 120),
              QColor(91, 155, 248) };
        break;
    case LiveOverlay::Theme::Gray:
        c = { QColor(200, 200, 200), QColor(160, 160, 160), QColor(0, 0, 0), QColor(130, 130, 130),
              QColor(140, 140, 140), QColor(120, 120, 120), QColor(59, 130, 246), QColor(110, 110, 110),
              QColor(59, 130, 246) };
        break;
    default:
        c = { QColor(245, 245, 245), QColor(255, 255, 255), QColor(30, 30, 30), QColor(240, 240, 240),
              QColor(215, 215, 215), QColor(200, 200, 200), QColor(59, 130, 246), QColor(170, 170, 170),
              QColor(59, 130, 246) };
        break;
    }

    QPalette pal;
    pal.setColor(QPalette::Window, c.window);
    pal.setColor(QPalette::WindowText, c.text);
    pal.setColor(QPalette::Base, c.base);
    pal.setColor(QPalette::AlternateBase, c.window);
    pal.setColor(QPalette::Text, c.text);
    pal.setColor(QPalette::Button, c.button);
    pal.setColor(QPalette::ButtonText, c.text);
    pal.setColor(QPalette::ToolTipBase, c.base);
    pal.setColor(QPalette::ToolTipText, c.text);
    pal.setColor(QPalette::PlaceholderText, c.disabledText);
    pal.setColor(QPalette::Midlight, c.midlight);
    pal.setColor(QPalette::Mid, c.mid);
    pal.setColor(QPalette::Highlight, c.highlight);
    pal.setColor(QPalette::HighlightedText, Qt::white);
    pal.setColor(QPalette::Link, c.link);
    for (QPalette::ColorRole role : { QPalette::WindowText, QPalette::Text, QPalette::ButtonText })
        pal.setColor(QPalette::Disabled, role, c.disabledText);
    return pal;
}

static void applyAppTheme(LiveOverlay::Theme theme) {
    const QString qss = theme == LiveOverlay::Theme::Dark ? QStringLiteral(":/style/myblackstyle.qss")
                      : theme == LiveOverlay::Theme::Gray ? QStringLiteral(":/style/mygraystyle.qss")
                                                          : QStringLiteral(":/style/mywhitestyle.qss");
    qApp->setStyle(QStyleFactory::create("Fusion"));
    // 先设调色板：setStyleSheet 重新抛光控件时，palette(...) 才会取到新颜色
    qApp->setPalette(themePalette(theme));
    QFile styleFile(qss);
    styleFile.open(QFile::ReadOnly | QFile::Text);
    QTextStream ts(&styleFile);
    qApp->setStyleSheet(UiFont::styleSheet(ts.readAll()));
    styleFile.close();
    UiFont::refresh();
}

void MainWin::readIni() {
  QString inifile = ConfigManager::configFilePath();

  // 配置文件不存在时也照默认值走一遍：界面字体是随主题样式一起应用的
  QSettings settings(inifile, QSettings::IniFormat);
  style = settings.value("style", "dark").toString();
  setTheme(Appearance::themeFromKey(style), false);

  Language = settings.value("Language", "System").toString();
  setLanguage(Language, false);
}


void MainWin::setupAppearanceUi() {
    for (int i = 0; i < Appearance::languageKeys().size(); ++i) ui->ui_language_comb->addItem(QString());
    for (int i = 0; i < Appearance::themeKeys().size(); ++i) ui->theme_comb->addItem(QString());

    // 第一项是默认字体（数据为空串）。不给每项设 FontRole：几百个字体逐个加载会很慢
    ui->ui_font_family_comb->addItem(QString(), QString());
    const QStringList families = QFontDatabase::families();
    for (const QString& family : families) {
        if (!family.startsWith(QLatin1Char('.'))) ui->ui_font_family_comb->addItem(family, family);
    }
    new WheelGuard(ui->ui_font_family_comb);
    new WheelGuard(ui->ui_font_size_spin);

    connect(ui->ui_language_comb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (index < 0) return;
        setLanguage(Appearance::languageKeys().at(index), true);
    });
    connect(ui->theme_comb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (index < 0) return;
        setTheme(Appearance::themeAt(index), true);
    });
}

void MainWin::retranslateAppearanceItems() {
    const QSignalBlocker blockLang(ui->ui_language_comb);
    const QSignalBlocker blockTheme(ui->theme_comb);
    ui->ui_language_comb->setItemText(0, tr("Follow system"));
    ui->ui_language_comb->setItemText(1, QStringLiteral("中文"));      // 语言名用它自己的文字，换了界面语言也认得出
    ui->ui_language_comb->setItemText(2, QStringLiteral("English"));
    ui->theme_comb->setItemText(0, tr("Light"));
    ui->theme_comb->setItemText(1, tr("Gray"));
    ui->theme_comb->setItemText(2, tr("Dark"));
    ui->ui_font_family_comb->setItemText(0, tr("Default"));
    if (!m_missingFontFamily.isEmpty()) {
        ui->ui_font_family_comb->setItemText(ui->ui_font_family_comb->findData(m_missingFontFamily),
                                             tr("%1 (not installed)").arg(m_missingFontFamily));
    }
}

void MainWin::syncAppearanceCombos() {
    const QSignalBlocker blockLang(ui->ui_language_comb);
    const QSignalBlocker blockTheme(ui->theme_comb);
    ui->ui_language_comb->setCurrentIndex(Appearance::languageIndex(Language));
    ui->theme_comb->setCurrentIndex(Appearance::themeIndex(Appearance::themeFromKey(style)));
}

void MainWin::applyUiFont() {
    const AppConfig& config = ConfigManager::instance().config();
    UiFont::setCurrent(config.uiFontFamily, config.uiFontSize);
    setTheme(Appearance::themeFromKey(style), false);
    alignSettingsCards();
    QTimer::singleShot(0, m_fontFitter, &WindowFontFitter::fit);
}

void MainWin::setTheme(LiveOverlay::Theme theme, bool persist) {
    applyAppTheme(theme);
    m_liveOverlay->setTheme(theme);
    style = Appearance::themeKey(theme);
    if (persist) {
        QSettings setting(ConfigManager::configFilePath(), QSettings::IniFormat);
        setting.setValue("style", style);
    }
    syncAppearanceCombos();
}

void MainWin::setLanguage(const QString& key, bool persist) {
    Language = Appearance::languageKeys().contains(key) ? key : QStringLiteral("System");
    if (persist) {
        QSettings setting(ConfigManager::configFilePath(), QSettings::IniFormat);
        setting.setValue("Language", Language);
    }

    // 先拆再装：同一个翻译器对象重复安装会叠加；拆和装各发一次语言变化事件，界面据此重新翻译
    qApp->removeTranslator(&mTranslator);
    if (mTranslator.load(Appearance::translationResource(Language, QLocale::system().name()))) {
        qApp->installTranslator(&mTranslator);
    }
    syncAppearanceCombos();
}


void MainWin::onHotkeyPressed() {
    LOG_DEBUG(QString("Activated:" + ui->shortcut_edit->getShortCut()));
    if (m_workflow->state() == WorkflowState::Idle) startDictation();
    else stopDictation();
}

void MainWin::syncMouseHold() {
    const MouseHoldConfig& c = ConfigManager::instance().config().mouseHold;
    m_holdGesture->configure(MouseHoldGesture::kButtonLeft, c.holdMs);
    m_holdGesture->setEnabled(c.enabled);
    // 关闭时彻底摘掉钩子：全局钩子会让每次鼠标事件都先经过本进程，没必要常驻
    if (c.enabled) m_mouseHook->start();
    else m_mouseHook->stop();
}

void MainWin::onMouseHoldStarted() {
    // 已在听写（快捷键开的或上一次长按还没收尾）时不抢：停止权属于发起方
    if (m_workflow->state() != WorkflowState::Idle) return;
    // 左键在本程序自己的窗口里按住是在拖滑块、点按钮之类的操作，不是要听写；
    // 按下后光标可能已移动，这里按当前光标位置判断，拖动滑块时光标仍在窗口内
    if (QApplication::widgetAt(QCursor::pos())) return;
    if (!startDictation()) return;
    m_holdOwned = true;
    m_recorderService->keepWholeRecording();
    // start() 失败时会同步退回 Idle，此时不该再亮浮标
    if (m_workflow->state() != WorkflowState::Idle) m_holdBadge->begin(QCursor::pos());
}

void MainWin::onMouseHoldEnded() {
    m_holdBadge->end();
    if (!m_holdOwned) return;
    m_holdOwned = false;
    if (m_workflow->state() != WorkflowState::Idle) stopDictation();
}

void MainWin::setDictationIndicator(bool recording) {
    m_indicatorRecording = recording;
    ui->hotkey_status_dot->setListening(recording);
    ui->hotkey_status_text->setText(recording ? tr("Recording") : tr("Idle"));
}

bool MainWin::startDictation() {
    if (m_fileWidget->isBusy()) {
        LOG_WARN("File transcription in progress, dictation hotkey ignored");
        m_liveOverlay->hideOverlay();
        return false;
    }
    const auto& config = ConfigManager::instance().config();
    if (config.autoLanguageActive()) {
        if (autoLanguageBlocked(config)) {
            m_liveOverlay->hideOverlay();
            return false;
        }
        const QStringList repos = recognitionRepos(config);
        if (std::any_of(repos.begin(), repos.end(),
                        [this](const QString& r) { return m_sherpaInstaller->isInstalling(r); })) {
            LOG_ERROR("Auto language model is being installed");
            notify(NotifyLevel::Info, tr("模型正在下载"), tr("下载完成后即可开始听写"));
            m_liveOverlay->hideOverlay();
            return false;
        }
        if (!std::all_of(repos.begin(), repos.end(), &SherpaInstaller::isInstalled)) {
            LOG_ERROR("Auto language model is not installed");
            notify(NotifyLevel::Warning, tr("本地模型未安装"), tr("请在实时转录页重新选一次自动识别的组合，下载所需模型"));
            m_liveOverlay->hideOverlay();
            return false;
        }
    } else if (config.backend == AsrBackendKind::Sherpa) {
        const QString repoId = ModelRegistry::FindByDisplayName(config.sherpa.languageModel,
                                                                config.sherpa.localModelRepoId);
        if (!m_sherpaInstaller->isInstalled(repoId)) {
            LOG_ERROR("Current model is not installed, please install it first");
            notify(NotifyLevel::Warning, tr("本地模型未安装"), tr("请先在\"转录设置\"页下载当前语言的模型"));
            m_liveOverlay->hideOverlay();
            return false;
        }
        if (m_sherpaInstaller->isInstalling(repoId)) {
            LOG_ERROR("Current model is being installed");
            notify(NotifyLevel::Info, tr("模型正在下载"), tr("下载完成后即可开始听写"));
            m_liveOverlay->hideOverlay();
            return false;
        }
    }

    m_recorderService->setDeviceOverride(AutoModeRules::recordingOverride(
        config, m_callScene->microphone(), m_transcriptWidget->listenDevice()));
    m_workflow->start();
    setDictationIndicator(m_workflow->state() != WorkflowState::Idle);

    const quint64 session = ++m_dictationSession;
    if (m_transcriptionService) {
        m_transcriptionService->checkTranslationModel([this, session](ModelCheck check, const QString& model) {
            if (check != ModelCheck::Missing || session != m_dictationSession
                || m_workflow->state() == WorkflowState::Idle) return;
            stopDictation();
            notify(NotifyLevel::Warning, QStringLiteral("翻译模型不可用"), missingModelMessage(model));
        });
    }
    return true;
}

void MainWin::stopDictation() {
    m_pendingSwitch.userStopped();
    haltDictation();
}

void MainWin::haltDictation() {
    m_workflow->stop();
    setDictationIndicator(false);
}

void MainWin::onStateChanged(WorkflowState state)
{
    updateCrashActivity();
    setSettingsLocked(state != WorkflowState::Idle);
    m_transcriptWidget->setRecording(state != WorkflowState::Idle || (m_listen && m_listen->isActive()));
    m_controlBar->setWorkflowState(state);
    // 按了停止之后录音器已经关掉，还在识别剩下的句子时暂停按钮点了没用
    if (state == WorkflowState::Stopping) {
        m_dictationStopping = true;
        m_liveOverlay->setPaused(false);
    } else if (state == WorkflowState::Loading || state == WorkflowState::Idle) {
        m_dictationStopping = false;
    }
    m_liveOverlay->setPauseEnabled(!m_dictationStopping && state != WorkflowState::Idle && state != WorkflowState::Error);

    switch (state) {
    case WorkflowState::Loading:
        // 新一轮录音：旧按钮对应的是上一句话，留着容易误点
        m_suggestBar->dismiss();
        m_handledSnippetIds.clear();
        m_liveCaption->clear();
        syncLiveCaption(); 
        m_liveOverlay->setLoading();
        m_liveOverlay->showOnScreen();
        break;
    case WorkflowState::Recording:
        m_liveOverlay->setListening();
        m_liveOverlay->showOnScreen();
        if (ConfigManager::instance().config().effectiveContinuousMode()
            && !m_recorderService->isVoiceActive()) {
            m_liveOverlay->hideTimerStart();
        }
        else {
            m_liveOverlay->hideTimerStop();   
        }
        break;
    case WorkflowState::Transcribing:
        m_liveOverlay->hideTimerStop();
        m_liveOverlay->setTranscribe();
        m_liveOverlay->showOnScreen();
        break;
    case WorkflowState::Processing:
        // 还有句子在排队识别、或用户仍在说话时不能开始倒计时：
        // 识别一句常要好几秒，首句出结果后后面的句子还在转写，4 秒一到浮窗就会在录音中消失
        if (m_workflow->pendingCount() > 0 || m_recorderService->isVoiceActive()) {
            m_liveOverlay->hideTimerStop();
        }
        else {
            m_liveOverlay->hideTimerStart();
        }
        break;
    case WorkflowState::Idle:
        setDictationIndicator(false);
        m_liveOverlay->endRecording();
        // 录音被别的途径结束（快捷键、出错）时浮标不能留着
        m_holdBadge->end();
        m_holdOwned = false;
        if (m_pendingSwitch.pending()) {
            QTimer::singleShot(0, this, [this, todo = m_pendingSwitch.take()]() {
                todo.apply();
                if (todo.resume) resumeDictationAfterSwitch();
                else if (todo.interrupted)
                    notify(NotifyLevel::Info, QStringLiteral("已停止录音"),
                           QStringLiteral("录音设备和输入方式已恢复为原来的设置，需要时请重新开始"));
            });
        }
        // 有字幕时多留一会儿，让用户看清最终结果；期间若又开始了新一轮录音就不能再隐藏
        QTimer::singleShot(m_liveOverlay->hasCaption() ? 1800 : 200, this, [this]() {
            if (m_workflow->state() != WorkflowState::Idle) return;
            if (m_suggestBar->isVisible()) m_liveOverlay->setResting();
            m_liveOverlay->hideOverlay();
        });
        break;
    case WorkflowState::Error:
        QTimer::singleShot(200, [this]() {
            m_liveOverlay->hideOverlay();
            });
        break;
    default:
        break;
    }
    // 放在最后：重开听写要排在文件转录续跑之前
    m_fileWidget->setDictating(state != WorkflowState::Idle);
}

void MainWin::setSettingsLocked(bool locked)
{
    m_settings->setDictating(locked);
}

void MainWin::onNewLogEntry(const QString& entry)
{
    if (ui && ui->config_log_edit) {
        QTextCursor cursor = ui->config_log_edit->textCursor();
        cursor.movePosition(QTextCursor::End);

        // 只按 "[时间] LEVEL | 正文" 里的级别字段着色；正文里的 error=0 之类文字不能让 DEBUG 行变红
        const int levelStart = entry.indexOf("] ");
        const int levelEnd = levelStart < 0 ? -1 : entry.indexOf(" | ", levelStart);
        const QString level = levelEnd < 0 ? QString() : entry.mid(levelStart + 2, levelEnd - levelStart - 2);

        QTextCharFormat format;
        if (level == QLatin1String("ERROR")) {
            format.setForeground(QColor("#FF3333"));
            format.setFontWeight(QFont::Bold);
        }
        else if (level == QLatin1String("WARN")) {
            format.setForeground(QColor("#FFA500"));
            format.setFontWeight(QFont::Bold);
        }
        else if (level == QLatin1String("DEBUG")) {
            format.setForeground(QColor("#007799"));
            format.setFontWeight(QFont::Normal);
        }
        else if (level == QLatin1String("INFO")) {
            format.setForeground(QColor("#00A854"));
            format.setFontWeight(QFont::Normal);
        }
        else {
            format.setForeground(QColor("#333333"));
            format.setFontWeight(QFont::Normal);
        }

        cursor.setCharFormat(format);
        cursor.insertText(entry + "\n");
    }
}

void MainWin::notify(NotifyLevel level, const QString& titleCN, const QString& causeCN)
{
    QString text = titleCN;
    if (!causeCN.isEmpty()) text += QString("\n%1").arg(causeCN);
    switch (level) {
    case NotifyLevel::Info:
        InforBar::info("", text, InforBarPosition::I_BOTTOM_RIGHT, this);
        break;
    case NotifyLevel::Success:
        InforBar::success("", text, InforBarPosition::I_BOTTOM_RIGHT, this);
        break;
    case NotifyLevel::Warning:
        InforBar::warning("", text, InforBarPosition::I_BOTTOM_RIGHT, this);
        break;
    case NotifyLevel::Error:
        InforBar::error("", text, InforBarPosition::I_BOTTOM_RIGHT, this);
        break;
    }
}

void MainWin::showPermissionNotice(PermissionNotice::Permission permission, PermissionNotice::Source source)
{
    if (!m_permissionNotice) {
        // 不挂在主窗口下：主窗口收进托盘或处于横条模式时它也要看得见
        m_permissionNotice = new PermissionNotice();
        m_permissionNotice->setInjectSwitch(ui->inject_checkbox);
        m_permissionNotice->setGuideHost(this);
    }
    m_permissionNotice->report(permission, source);
}

void MainWin::onUpdateFound(const QString& version, const QString& downloadUrl, const QString& notes) {
    if (ui->about_page->isUserDriven()) return;

    QMessageBox msgBox(this);
    msgBox.setWindowTitle(tr("Update Available"));
    msgBox.setText(tr("A new version (%1) is available!").arg(version));
    msgBox.setInformativeText(tr("Would you like to download and install it now?"));

    msgBox.setDetailedText(notes);
    msgBox.setStandardButtons(QMessageBox::Ok | QMessageBox::Cancel);
    msgBox.setDefaultButton(QMessageBox::Ok);
    msgBox.setIcon(QMessageBox::Information);

    auto* neverAgain = new AnimatedCheckBox;
    neverAgain->setLabelText(tr("Do not remind me again"));
    msgBox.setCheckBox(neverAgain);

    int ret = msgBox.exec();

    if (neverAgain->isChecked()) {
        ConfigManager::instance().config().skipUpdateReminder = true;
        ConfigManager::instance().save();
        LOG_INFO("User opted out of update reminders");
    }

    if (ret == QMessageBox::Ok) {
        m_updateManager->downloadUpdate(UpdateManager::defaultDownloadPath());
        qDebug() << "Update download started...";
    }
}

void MainWin::onUpdateDownloaded(const QString& filePath) {
    auto result = QMessageBox::question(this, tr("Restart Required"),
        tr("Update downloaded successfully. The application will now close and restart to apply the update. Continue?"),
        QMessageBox::Yes | QMessageBox::No);

    if (result == QMessageBox::Yes) {
        QString err;
        if (m_updateManager->launchUpdaterAndPrepareExit(filePath, &err)) {
            qApp->exit();
        }
        else {
            notify(NotifyLevel::Error, tr("更新失败"), err);
        }
    }
}

void MainWin::onLoadConfig()
{
    LOG_DEBUG("Load Configuration");
    loadConfigToUI();
    const AppConfig& config = ConfigManager::instance().config();
    UiFont::setCurrent(config.uiFontFamily, config.uiFontSize);
    readIni();

    m_workflow->applyRecorderConfig();
    syncLiveCaption();
}

void MainWin::initSystemTray()
{
    trayMenu = new QMenu(this);
    connect(trayMenu, &QMenu::aboutToShow, this, &MainWin::rebuildTrayMenu);

    trayIcon = new QSystemTrayIcon(this);
    trayIcon->setContextMenu(trayMenu);

    QIcon icon;
    icon.addFile(QString::fromUtf8(":/title_icon"), QSize(), QIcon::Mode::Normal, QIcon::State::Off);
    if (icon.isNull()) {
        icon = QApplication::style()->standardIcon(QStyle::SP_ComputerIcon);
    }
    trayIcon->setIcon(icon);
    connect(trayIcon, &QSystemTrayIcon::activated, this, &MainWin::onTrayIconActivated);
    trayIcon->show();
}

void MainWin::rebuildTrayMenu()
{
    trayMenu->clear();
    const bool shown = isVisible() || m_controlBar->isVisible();
    LOG_DEBUG(QString("Tray | menu about to show, settings=%1 bar=%2").arg(isVisible()).arg(m_controlBar->isVisible()));
    trayMenu->addAction(shown ? tr("隐藏") : tr("显示"), this, &MainWin::toggleCurrentForm);
    if (m_liveOverlay->userHidden()) {
        trayMenu->addAction(tr("Show dictation window"), this, [this]() {
            m_liveOverlay->restoreFromUserHide();
            // 放大着的悬浮窗没在听写时也叫得回来：里面是历史
            if (m_workflow->state() != WorkflowState::Idle || m_liveOverlay->isEnlarged()) m_liveOverlay->showOnScreen();
        });
    }
    trayMenu->addAction(tr("退出"), this, &MainWin::onQuitApplication);
}

void MainWin::onTrayIconActivated(QSystemTrayIcon::ActivationReason reason)
{
    LOG_DEBUG(QString("Tray | activated reason=%1").arg(int(reason)));
    if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
        toggleCurrentForm();
    }
}

void MainWin::toggleCurrentForm()
{
    LOG_DEBUG(QString("Tray | toggleCurrentForm settings=%1 bar=%2").arg(isVisible()).arg(m_controlBar->isVisible()));
    if (isVisible()) onHideWindow();
    else if (m_controlBar->isVisible()) hideControlBar();
    else showCurrentForm();
}

void MainWin::showCurrentForm()
{
    if (ConfigManager::instance().config().barMode) {
        movePagesTo(false);
        showControlBar();
    } else {
        movePagesTo(true);
        onShowWindow();
    }
}

void MainWin::movePagesTo(bool settingsWindow)
{
    if (m_pagesInSettings == settingsWindow) return;
    if (settingsWindow) {
        m_panel->showPage(PanelState::Page::None);
        m_panel->releaseSharedPages();
        // 顶层：实时转录、文件转录、设置、关于；词典归在设置菜单里，排在指令设置之后
        const bool first = !m_pagesShownOnce;
        ui->tabWidget->insertTab(0, m_transcriptWidget, tr("Live Transcript"));
        ui->tabWidget->insertTab(1, m_fileWidget, tr("File Transcription"));
        ui->settings_stack->insertWidget(ui->settings_stack->indexOf(ui->snippets) + 1, m_termWidget);
        if (first) ui->tabWidget->setCurrentWidget(m_transcriptWidget);
        m_pagesShownOnce = true;
    } else {
        ui->tabWidget->removeTab(ui->tabWidget->indexOf(m_transcriptWidget));
        ui->tabWidget->removeTab(ui->tabWidget->indexOf(m_fileWidget));
        ui->settings_stack->removeWidget(m_termWidget);
        m_panel->takeBackSharedPages(m_transcriptWidget, m_termWidget, m_fileWidget);
    }
    m_pagesInSettings = settingsWindow;
}

QList<QPair<QWidget*, QString>> MainWin::settingsPages() const
{
    QList<QPair<QWidget*, QString>> pages = {
        { ui->basic_settings, tr("Basic Settings") },
        { ui->local_recognition, tr("Transcription Settings") },
        { ui->ai_anhancement, tr("Polish & Translation") },
        { ui->voice_settings, tr("Voice Settings") },
        { ui->snippets, tr("Command Settings") },
    };
    // 词典借给横条面板时不在主窗口
    if (m_pagesInSettings) pages.append({ m_termWidget, tr("Dictionary") });
    pages.append({ ui->appearance, tr("Software Settings") });
    return pages;
}

void MainWin::setupSettingsMenu()
{
    connect(ui->tabWidget, &QTabWidget::tabBarClicked, this, [this](int index) {
        if (ui->tabWidget->widget(index) != ui->settings_tab) return;
        // 等标签切过去再弹，菜单贴在标签下沿
        QTimer::singleShot(0, this, [this]() {
            QMenu menu(this);
            for (const auto& [page, title] : settingsPages()) {
                QAction* action = menu.addAction(title);
                action->setCheckable(true);
                action->setChecked(ui->settings_stack->currentWidget() == page);
                connect(action, &QAction::triggered, this, [this, page = page]() { showSettingsPage(page); });
            }
            QTabBar* bar = ui->tabWidget->tabBar();
            const QRect tab = bar->tabRect(ui->tabWidget->indexOf(ui->settings_tab));
            menu.exec(bar->mapToGlobal(tab.bottomLeft()));
        });
    });
    connect(ui->settings_stack, &QStackedWidget::currentChanged, this, &MainWin::refreshSettingsTabText);
    refreshSettingsTabText();
}

void MainWin::showSettingsPage(QWidget* page)
{
    ui->settings_stack->setCurrentWidget(page);
    ui->tabWidget->setCurrentWidget(ui->settings_tab);
}

void MainWin::refreshSettingsTabText()
{
    QString text = tr("Settings");
    for (const auto& [page, title] : settingsPages()) {
        if (page == ui->settings_stack->currentWidget()) text += QStringLiteral(" · ") + title;
    }
    ui->tabWidget->setTabText(ui->tabWidget->indexOf(ui->settings_tab), text + QStringLiteral(" ▾"));
}

void MainWin::refreshFormSwitchIcon()
{
    if (!m_formSwitchBtn) return;
    const QPalette pal = palette();
    const QColor glyph = ToolIcon::stateColor(pal, ToolIcon::State::Normal);
    constexpr int kSize = 22;
    QIcon icon;
    for (const bool hover : { false, true }) {
        QPixmap pm = QPixmap::fromImage(ToolIcon::renderTile(QStringLiteral(":/tool_compact"), kSize * 2, pal, QColor(), glyph, hover));
        pm.setDevicePixelRatio(2.0);
        icon.addPixmap(pm, hover ? QIcon::Active : QIcon::Normal);
    }
    m_formSwitchBtn->setIcon(icon);
}

void MainWin::switchToBar()
{
    const QPoint at = pos();
    ConfigManager::instance().config().barMode = true;
    ConfigManager::instance().save();
    movePagesTo(false);
    hide();
    m_controlBar->showAt(at);
    m_controlBar->raise();
    ForegroundWindow::bringToFront(m_controlBar->winId());
}

void MainWin::switchToSettings()
{
    const QPoint at = m_controlBar->pos();
    ConfigManager::instance().config().barMode = false;
    ConfigManager::instance().save();
    hideControlBar();
    movePagesTo(true);
    move(FloatingWindow::place(at, size(), FloatingWindow::availableScreens(), FloatingWindow::primaryScreenArea()));
    onShowWindow();
}

void MainWin::showControlBar()
{
    m_controlBar->showAtSavedPosition();
    m_controlBar->raise();
    ForegroundWindow::bringToFront(m_controlBar->winId());
}

void MainWin::hideControlBar()
{
    // 面板紧贴横条，横条藏起来时面板不能留在原地
    m_panel->showPage(PanelState::Page::None);
    m_controlBar->hide();
}

void MainWin::onShowWindow()
{
    showNormal();       
    activateWindow();   
    raise();            
}

void MainWin::onHideWindow()
{
    // 只 hide，不能再置最小化标志，见 changeEvent 注释
    hide();
}

void MainWin::onQuitApplication()
{
    LOG_DEBUG("Quit requested");
    if (trayIcon) {
        trayIcon->hide();
    }
    qApp->exit(0);
}


void MainWin::loadEouClassifier()
{
    if (!EouModelManager::isReady()) return;
    QPointer<LiveSpeech> live = m_recorderService->liveSpeech();
    live->loadScorer(AppPaths::eouModelDir());
    // 模型只训练过部分语言，其它语言不打分（-1 即不扣下）
    m_workflow->setCompletionScorer([live](const QString& text) {
        const QString code = LanguageCatalog::codeOf(ConfigManager::instance().config().sherpa.languageModel);
        return live && EouModelManager::supports(code) ? live->completeProbability(text) : -1.f;
    });
}

void MainWin::setupCallSceneUi()
{
    m_callScene = new CallSceneController(this);
    connect(m_callScene, &CallSceneController::errorOccurred, this,
            [this](const QString& title, const QString& cause) { notify(NotifyLevel::Error, title, cause); });
    connect(m_callScene, &CallSceneController::sceneChanged, this, &MainWin::applyCallScene);
    ui->audio_preset_widget->setServices(m_callScene, ui->recording_equ_comb, ui->output_equ_comb);
    connect(ui->audio_preset_widget, &AudioPresetWidget::sceneRequested, this, &MainWin::switchCallScene);
    connect(ui->audio_preset_widget, &AudioPresetWidget::errorOccurred, this,
            [this](const QString& title, const QString& cause) { notify(NotifyLevel::Error, title, cause); });
    ui->audio_preset_label->setVisible(CallSceneController::supported());
    ui->audio_preset_widget->setVisible(CallSceneController::supported());
}

void MainWin::switchCallScene(CallScene scene)
{
    if (scene != CallScene::Daily && !ui->voice_card->isVoiceReady()) {
        notify(NotifyLevel::Error, QStringLiteral("无法切换通话场景"),
               QStringLiteral("请先在“语音设置”页下载目标语言的音色"));
        applyCallScene(m_callScene->scene());
        return;
    }
    const bool fromDaily = m_callScene->scene() == CallScene::Daily;
    if (fromDaily && scene != CallScene::Daily) {
        m_translateBeforeCall = ui->translate_enabled_checkbox->isChecked();
        m_continuousBeforeCall = m_transcriptWidget->autoListenCheckBox()->isChecked();
    }
    m_callScene->setScene(scene, ui->recording_equ_comb->currentText());
}

void MainWin::applyCallScene(CallScene scene)
{
    const bool inCall = scene != CallScene::Daily;

    // 通话场景要朗读自己的译文，自动模式不朗读
    if (inCall) leaveAutoLanguage(QStringLiteral("通话场景需要朗读译文"));

    const bool wasInCall = !ui->output_equ_comb->isEnabled();
    ui->output_equ_comb->setEnabled(!inCall);
    m_recorderService->setDeviceOverride(m_callScene->microphone());
    ui->voice_card->setCallDevice(m_callScene->playbackDevice());

    // 通话时文字不能打进前台窗口（多半是聊天框）
    m_workflow->setInjectEnabled(!inCall && m_transcriptWidget->injectToForeground());
    if (inCall) {
        ui->translate_enabled_checkbox->setChecked(true);
        m_transcriptWidget->autoListenCheckBox()->setChecked(true);
    } else if (wasInCall) {
        ui->translate_enabled_checkbox->setChecked(m_translateBeforeCall);
        m_transcriptWidget->autoListenCheckBox()->setChecked(m_continuousBeforeCall);
    }
}

void MainWin::setupLanguageCombo()
{
    QComboBox* comb = ui->language_comb;
    for (const QString& key : ModelRegistry::GetLanguages()) {
        comb->addItem(LanguageCatalog::displayName(key), key);
    }
}

void MainWin::refreshLanguageComboTexts()
{
    QComboBox* comb = ui->language_comb;
    const QSignalBlocker blocker(comb);  
    for (int i = 0; i < comb->count(); ++i) {
        comb->setItemText(i, LanguageCatalog::displayName(comb->itemData(i).toString()));
    }
    comb->setEditText(comb->itemText(comb->currentIndex()));
}

QString MainWin::currentLanguageKey() const
{
    return ui->language_comb->currentData().toString();
}
