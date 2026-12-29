#include "ListenChannel.h"

#include "services/LiveCaptionPipeline.h"
#include "services/RecorderService.h"
#include "services/TranscriptionService.h"
#include "services/WorkflowManager.h"
#include "sherpa/LanguageCatalog.h"
#include "sherpa/SherpaConfig.h"
#include "services/interfaces/local_recognizer.h"
#include "sherpa/LocalRecognizerFactory.h"
#include "sherpa/SherpaInstaller.h"
#include "translation/LanguageRouting.h"

#include <QMediaDevices>
#include <QAudioDevice>

ListenChannel::ListenChannel(QNetworkAccessManager* networkManager, TextPolishService* polish,
                             TranslationService* translation, QObject* parent)
    : QObject(parent)
{
    m_sherpa = createLocalRecognizer(this);
    m_recorder = new AudioRecorderService(m_config, this);
    m_transcription = new TranscriptionService(networkManager, m_sherpa, polish, translation, m_config, this);
    m_workflow = new WorkflowManager(m_config, this);
    m_workflow->initialize(m_recorder, m_transcription, m_sherpa);
    m_workflow->setInjectEnabled(false);
    m_caption = new LiveCaptionPipeline(m_recorder, m_workflow, m_transcription, this);

    connect(m_workflow, &WorkflowManager::utterancePending, this, &ListenChannel::pending);
    connect(m_workflow, &WorkflowManager::utteranceTranslated, this, &ListenChannel::translated);
    connect(m_workflow, &WorkflowManager::transcriptionResultReady, this, &ListenChannel::resultReady);
    connect(m_workflow, &WorkflowManager::errorOccurred, this, &ListenChannel::errorOccurred);
    connect(m_workflow, &WorkflowManager::microphoneDenied, this, &ListenChannel::microphoneDenied);
    connect(m_sherpa, &LocalRecognizer::loadFailed, this, &ListenChannel::errorOccurred);
    connect(m_workflow, &WorkflowManager::stateChanged, this,
            [this](WorkflowState state) {
                if (state == WorkflowState::Idle) m_caption->unload();
                emit activeChanged(state != WorkflowState::Idle);
            });
}

AppConfig ListenChannel::makeConfig(const AppConfig& base, const QString& device)
{
    AppConfig c = base;
    QString theirs = languageCodeForStored(base.polish.targetLang);
    if (theirs.startsWith(QLatin1String("zh-"))) theirs = QStringLiteral("zh");
    c.sherpa.languageModel = LanguageCatalog::keyOfCode(theirs);
    c.sherpa.localModelRepoId.clear();
    c.sherpa.hotwords = {};
    // 这个通道的语言按语言对固定，不做自动识别
    c.sherpa.autoLanguage.clear();

    const QString mine = resolveSourceCode(QStringLiteral("auto"), LanguageCatalog::codeOf(base.sherpa.languageModel));
    const QString display = displayNameForLanguageCode(mine);
    c.polish.targetLang = base.polish.usesLocalTranslation() ? (display.isEmpty() ? mine : display)
                                                            : promptNameForStored(mine);
    c.polish.translateEnabled = true;
    c.polish.enableAiEnhancement = false;
    // 替换规则是为我的语言写的
    c.replaceRules.clear();

    c.audio.deviceName = device;
    c.continuousMode = true;
    c.autoStopEnabled = false;
    c.injectToForeground = false;
    return c;
}

bool ListenChannel::start(const AppConfig& base, const QString& device)
{
    if (isActive()) return true;
    const QString title = QStringLiteral("无法听对方说话");

    bool found = false;
    for (const QAudioDevice& d : QMediaDevices::audioInputs()) found = found || d.description() == device;
    if (!found) {
        emit errorOccurred(title, QStringLiteral("请在实时转录页底部选择能录到对方声音的设备，例如 Voicemeeter Out B1"));
        return false;
    }
    if (device == base.audio.deviceName) {
        emit errorOccurred(title, QStringLiteral("听对方的设备和你的录音设备是同一个，请把基础设置里的录音设备改成真实麦克风"));
        return false;
    }

    AppConfig config = makeConfig(base, device);
    if (config.backend == AsrBackendKind::Sherpa) {
        const QString& language = config.sherpa.languageModel;
        for (const QString& name : ModelRegistry::GetModelsByLanguage(language)) {
            const QString repoId = ModelRegistry::FindByDisplayName(language, name);
            if (repoId.isEmpty() || !SherpaInstaller::isInstalled(repoId)) continue;
            config.sherpa.localModelRepoId = name;
            break;
        }
        if (config.sherpa.localModelRepoId.isEmpty()) {
            emit errorOccurred(title, QStringLiteral("对方语言还没有已下载的识别模型，请先在转录设置里切到该语言下载一个"));
            return false;
        }
    }

    m_config = config;
    m_workflow->applyRecorderConfig();
    // 识别对方语言的流式模型：装了才用（不在这里下载），没有时断句只靠 VAD
    m_caption->clear();
    const QString streaming = ModelRegistry::StreamingModelFor(config.sherpa.languageModel);
    if (!streaming.isEmpty() && SherpaInstaller::isInstalled(streaming)) m_caption->load(streaming, 1);
    m_workflow->start();
    return isActive();
}

LiveCaptionModel* ListenChannel::captionModel() const
{
    return m_caption->model();
}

QString ListenChannel::streamingRepoId() const
{
    return m_caption->loadedRepoId();
}

void ListenChannel::releaseStreamingModel()
{
    m_caption->unload(true);
}

void ListenChannel::loadPunctuation()
{
    if (m_sherpa->isModelLoaded() || m_sherpa->loadPending()) m_workflow->preloadModel(m_config);
}

void ListenChannel::stop()
{
    if (isActive()) m_workflow->stop();
}

bool ListenChannel::isActive() const
{
    return m_workflow->state() != WorkflowState::Idle;
}
