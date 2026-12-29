#ifndef MAINWIN_H
#define MAINWIN_H

#include <QMainWindow>
#include <QPropertyAnimation>
#include <QMessageBox>
#include <QSet>
#include <QHash>
#include <QSettings>
#include <QTranslator>
#include <qprocess.h>
#include <QSystemTrayIcon>
#include "utils/CrashHistory.h"
#include "ui/controls/LiveOverlay.h"
#include <QTableWidgetItem>
#include <QNetworkAccessManager>
#include <QElapsedTimer>
#include "services/WorkflowManager.h"
#include "utils/DownloadText.h"
#include "ui/controls/ModelComboBox.h"
#include "app/PendingSwitch.h"
#include "ui/controls/PermissionNotice.h"


class UpdateManager;
class WindowFontFitter;
class EouModelManager;
class OllamaClient;
class ConfigManager;
class AudioRecorderService;
class CallSceneController;
enum class CallScene;
class TranscriptionService; 
class WorkflowManager;
class TermsLibraryManager;
class DictionaryProfiles;
class SherpaInstaller;
class LocalRecognizer;
class ListenChannel;
class LiveOverlay;
class ControlBar;
class LiveTranscriptWidget;
class ExpandPanel;
class QToolButton;
class ModelDownloadTracker;
class TermWidget;
class FileTranscribeWidget;
class LiveCaptionModel;
class LiveCaptionPipeline;
class SnippetStore;
class SnippetPaster;
class SnippetSuggestBar;
class SnippetSearchPopup;
class PrefixWatcher;
class TextPolishService;
class DedicatedOllama;
class TranslationService;
class TranslationModelInstaller;
struct TranslationRoute;
class CudaInstaller;
class GpuRuntime;
class SettingsBinder;
class QTimer;
class DictationHistoryModel;
class DocsBridge;
class DocsSetupDialog;
class CaptionPreview;
class MouseHook;
class MouseHoldGesture;
class HoldRecordingBadge;


namespace Ui {
class MainWin;
}

class MainWin : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWin(QWidget *parent = nullptr);
    ~MainWin() override;

    QTranslator mTranslator;

    void initialize();
    void setupUiConnections();
    void readIni();
    // 退出前：停下输入，保存内容，停掉后台任务。之后进程直接结束，不走析构（见 AppLifecycle::exitsDirectly）
    void shutDown();

protected:
    virtual void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent* event) override;

public slots:
    void onShowWindow();
    void showCurrentForm();

private slots:
    void onTrayIconActivated(QSystemTrayIcon::ActivationReason reason);
    void showControlBar();
    void hideControlBar();
    void switchToBar();
    void switchToSettings();
    void toggleCurrentForm();
    void movePagesTo(bool settingsWindow);
    void refreshFormSwitchIcon();
    void onHideWindow();
    void onQuitApplication();
	void onNewLogEntry(const QString& logEntry);

private slots:
    void onUpdateFound(const QString& version, const QString& downloadUrl, const QString& notes);
    void onUpdateDownloaded(const QString& filePath);
    void onLoadConfig();
    void onHotkeyPressed();
    // 鼠标长按听写
    void onMouseHoldStarted();
    void onMouseHoldEnded();
    // 「输出」卡片
    void refreshDocsOutputUi();
    void openDocsSetup();
    void onStateChanged(WorkflowState newState);
    void onLocalModelActivated();
    void onModelUninstallRequested(const QString& repoId);
    bool isRecognitionBusy() const;
    void releaseRecognizersFor(const QStringList& repoIds);
    void onComputeModeChanged(bool toGpu);
    void ensureGpuVariant(const QString& repoId);
    void requestPreload();
    void settleGpuDetection(const char* reason);
    void onGpuDetectionFinished(bool ready);

private:
    void setupAppearanceUi();
    void retranslateAppearanceItems();
    void setTheme(LiveOverlay::Theme theme, bool persist);
    void setLanguage(const QString& key, bool persist);
    void syncAppearanceCombos();
    void fitToScreen();
    void alignSettingsCards();
    void applyUiFont();
    bool m_fittedToScreen = false;
    WindowFontFitter* m_fontFitter = nullptr;
    QString m_missingFontFamily;   // 配置里存着、本机却没装的字体，下拉框里单独补了一项

    void setSettingsLocked(bool locked);

    enum class NotifyLevel { Info, Success, Warning, Error };
    void notify(NotifyLevel level, const QString& titleCN, const QString& causeCN = {});
    void showPermissionNotice(PermissionNotice::Permission permission,
                              PermissionNotice::Source source = PermissionNotice::Source::Dictation);

    void registerSettings();
    void applySettings(unsigned effects);
    void loadConfigToUI();
    // 按配置装上或摘掉鼠标钩子，并把按键与时长交给手势识别
    void syncMouseHold();
    void updateAiEngineUi();
    void updateConnectionButton();
    void placeModelRow(bool inPolishCard);
    void placeUrlRow(bool alone);
    void onAiEngineChosen(AiEngine engine);
    AiEngine selectedAiEngine() const;
    void retranslateDynamicItems();
    void rebuildTranslationLanguages();
    void requestModelList();
    void refreshOpenWebUiModels();
    // 上次拉取失败时，在用户可能看模型列表的时机（打开 AI 增强页、AI 请求失败）补拉一次
    void refreshStaleModelList();
    void commitTypedModel();
    // 翻译模型下拉：首项"跟随润色模型"，其余为引擎里的模型；保留已保存但不在列表里的值
    void rebuildTranslateModelCombo(const QStringList& models);
    // 润色模型下拉：listed=false 表示没拉到列表（如服务没开），此时保留已保存的模型
    void rebuildPolishModelCombo(const QStringList& installed, bool listed);
    void updateTranslationUi();
    void updateVoiceLanguage();
    TranslationRoute currentTranslationRoute() const;
    ModelComboBox::Badge translationBadge(const QString& key) const;
    QString recognitionLanguageCode() const;
    void refreshTranscriptLanguages();
    void applyDictionaryRules(bool full);
    void swapRecognitionAndTarget();
    // 实时转录页上选了自动识别语言的组合
    void chooseAutoLanguage(const QString& pair);
    // 改写自动模式（空串 = 关闭）并让录音、字幕、页面、模型跟上；手动选的语言、模型、翻译设置不动
    void setAutoLanguage(const QString& pair, bool preload = true);
    void leaveAutoLanguage(const QString& why);
    void refreshAutoDownloadProgress();
    bool autoLanguageBlocked(const AppConfig& config);
    // resume：正在录音时，切换完是否接着录
    void runWhenIdle(const std::function<void()>& apply, bool resume = true);
    void resumeDictationAfterSwitch();

    bool startDictation();

    // 上次是崩溃退出的话，说明文字恢复到了哪里，并把崩溃报告存进数据目录
    void reportLastCrash();
    void collectCrashReport(const CrashHistory::Crash& crash, int attempt);
    void resumeRecording(int activity);
    void updateCrashActivity();

    quint64 m_dictationSession = 0;
    bool m_dictationStopping = false;   // 已按停止，还在识别剩下的句子
    void setDictationIndicator(bool recording);
    void stopDictation();
    void haltDictation();   // 只停录音；切换语言时用，之后还可能接着录

    void setupLanguageCombo();
    void refreshLanguageComboTexts();
    QString currentLanguageKey() const;
    void initSystemTray();
    void rebuildTrayMenu();

    void syncLiveCaption();
    void placeSuggestBar();   // 指令条摆到悬浮窗卡片旁边
    void updateSnippetSuggestions(const QString& spokenText);

    Ui::MainWin *ui;

    QSystemTrayIcon* trayIcon;
    QToolButton* m_formSwitchBtn = nullptr;
    QString m_liveShownText;                  // 刚补完译文的这句的最终文字，结果信号到了据此跳过重复追加
    bool m_liveShownValid = false;
    bool m_urlRowAlone = false;
    bool m_modelRowInPolishCard = false;
    bool m_pagesInSettings = false;
    QMenu* trayMenu;

    QNetworkAccessManager* m_networkManager = nullptr;
    LiveOverlay* m_liveOverlay = nullptr;
    ControlBar* m_controlBar = nullptr;
    LiveTranscriptWidget* m_transcriptWidget = nullptr;
    ModelDownloadTracker* m_downloadTracker = nullptr;
    ExpandPanel* m_panel = nullptr;
    TermWidget* m_termWidget = nullptr;
    FileTranscribeWidget* m_fileWidget = nullptr;
    LiveCaptionModel* m_captionModel = nullptr;
    SnippetStore* m_snippetStore = nullptr;
    SnippetPaster* m_snippetPaster = nullptr;
    SnippetSuggestBar* m_suggestBar = nullptr;
    QSet<QString> m_handledSnippetIds;   
    SnippetSearchPopup* m_searchPopup = nullptr;
    PrefixWatcher* m_prefixWatcher = nullptr; 
    LiveCaptionPipeline* m_liveCaption = nullptr;
    bool m_liveCaptionFailNotified = false;

    TextPolishService* m_textPolishService = nullptr;
    OllamaClient* m_ollamaClient = nullptr;
    DedicatedOllama* m_dedicatedOllama = nullptr;
    bool m_ollamaMissing = false;
    bool m_ollamaStopped = false;
    int m_ollamaStartChecks = 0;   // 点了"打开 Ollama"后还要轮询几次
    TranslationService* m_translationService = nullptr;
    TranslationModelInstaller* m_translationInstaller = nullptr;
    LocalRecognizer* m_sherpaManager = nullptr;
    SherpaInstaller* m_sherpaInstaller = nullptr;
    CudaInstaller* m_cudaInstaller = nullptr;
    GpuRuntime* m_gpuRuntime = nullptr;
    TermsLibraryManager* m_termsManager = nullptr;
    DictionaryProfiles* m_dictionaries = nullptr;
    UpdateManager* m_updateManager = nullptr;
    AudioRecorderService *m_recorderService = nullptr;
    CallSceneController* m_callScene = nullptr;
    // 进通话场景前的开关状态，回到日常时还原
    bool m_translateBeforeCall = false;
    bool m_continuousBeforeCall = false;
    void setupCallSceneUi();
    // 顶层"设置"标签点开是菜单，选中项切换 settings_stack；标签文字带上当前页名
    QList<QPair<QWidget*, QString>> settingsPages() const;
    void setupSettingsMenu();
    void showSettingsPage(QWidget* page);
    void refreshSettingsTabText();
    bool m_pagesShownOnce = false;
    // 断句模型按识别语言按需下载，好了后台加载再交给工作流；缺模型时听写照常
    void loadEouClassifier();
    EouModelManager* m_eouModels = nullptr;
    void switchCallScene(CallScene scene);
    void applyCallScene(CallScene scene);
    TranscriptionService *m_transcriptionService = nullptr;
    ListenChannel* m_listen = nullptr;
    void setupListenChannel();
    void updateLiveMode();
    void startLive();
    void stopLive();

    WorkflowManager *m_workflow = nullptr;
    SettingsBinder* m_settings = nullptr;
    QTimer* m_uiFontTimer = nullptr;
    QTimer* m_saveTimer = nullptr;   
    DocsBridge* m_docsBridge = nullptr;
    DocsSetupDialog* m_docsDialog = nullptr;
    CaptionPreview* m_captionPreview = nullptr;
    MouseHook* m_mouseHook = nullptr;
    MouseHoldGesture* m_holdGesture = nullptr;
    HoldRecordingBadge* m_holdBadge = nullptr;
    PermissionNotice* m_permissionNotice = nullptr;   // 首次缺权限时才建；独立顶层窗口，析构时手动删
    bool m_holdOwned = false;   // 这次录音由长按手势发起：只有它发起的，松开时才替它停
    QElapsedTimer m_failureNotifyTimer;
    QElapsedTimer m_injectWarnTimer;
    QElapsedTimer m_docsWarnTimer;
    QElapsedTimer m_modelRetryTimer;   // 失败后补拉的节流，服务长时间不在线时不连续请求
    bool m_modelListStale = false;     // 最近一次模型列表拉取失败
    DictationHistoryModel* m_history = nullptr;   
    bool m_indicatorRecording = false;  
    bool m_loadingSettings = false;
    PendingSwitch m_pendingSwitch;
    QSet<QString> m_autoDownloads;   // 自动模式这一批在下载（含刚下完）的模型
    bool m_userCancelledInstall = false;
    QHash<QString, QString> m_installFailCause;   // repoId -> 解压失败原因，用于覆盖笼统的"检查网络"提示
    QString m_autoGpuRepoId;   // 切到 GPU 模式时自动下载中的 GPU 版仓库，空 = 没有
    static constexpr int kGpuDetectionWaitMs = 5000;
    QTimer* m_detectTimer = nullptr;
    bool m_preloadDeferred = false;
    bool m_announceLoad = false;   // 用户选的模型加载完要报一声
    bool m_lastLoadOk = false;
    bool m_detectionTimedOut = false;
    DownloadGroupProgress m_translateProgress; 

    bool isTriggered = false;

    QString style;
    QString Language;
};

#endif 

