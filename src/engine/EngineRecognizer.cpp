#include "EngineRecognizer.h"

#include <QElapsedTimer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>
#include <algorithm>

#include "utils/AppPaths.h"
#include "utils/Logger.h"

using EngineProtocol::Message;
using EngineProtocol::Type;

EngineRecognizer::EngineRecognizer(QString enginePath, Models models, QObject* parent)
    : LocalRecognizer(parent), m_enginePath(std::move(enginePath)), m_models(std::move(models))
{
    m_idleTimer = new QTimer(this);
    m_idleTimer->setSingleShot(true);
    m_idleTimer->setInterval(kIdleUnloadMs);
    connect(m_idleTimer, &QTimer::timeout, this, [this]() {
        // 停止录音就开始计时，很长的录音可能到点还没识别完，这时卸载整段文字就没了
        if (!m_tasks.isEmpty() || isBusy()) {
            m_idleTimer->start();
            return;
        }
        LOG_INFO("Model idle over 30 minutes, engine process stopped to free memory");
        unloadModel();
        emit idleUnloaded();
    });

    m_watchdog = new QTimer(this);
    m_watchdog->setInterval(1000);
    connect(m_watchdog, &QTimer::timeout, this, [this]() { tick(); });
}

EngineRecognizer::~EngineRecognizer()
{
    // 刚换下来、还没收尾的旧进程也在里面
    for (QProcess* process : findChildren<QProcess*>()) {
        process->disconnect(this);
        process->kill();
        process->waitForFinished(1000);
    }
}

qint64 EngineRecognizer::enginePid() const
{
    return m_process ? m_process->processId() : 0;
}

qint64 EngineRecognizer::nowMs() const
{
    QElapsedTimer t;
    t.start();
    return t.msecsSinceReference();
}

int EngineRecognizer::transcribeLimitSec(qsizetype bytes, int sampleRate)
{
    // 长录音按不超过 2 分钟的段识别，每完成一段都会重新计时。
    // 最慢的本地模型在旧机器上也接近实时，6 倍再加 30 秒只会拦住真的卡死的
    const double seconds = sampleRate > 0 ? double(bytes) / 2 / sampleRate : 0;
    return 30 + int(6 * std::min(seconds, 120.0));
}

bool EngineRecognizer::loadPending() const
{
    return std::any_of(m_tasks.begin(), m_tasks.end(), [](const Task& t) { return t.load; });
}

bool EngineRecognizer::reloadModel(const AppConfig& config)
{
    m_voiceThreshold = config.audio.voiceThreshold;
    if (!m_models.exists(config)) {
        LOG_WARN("No matching model found!");
        return false;
    }
    // 有加载在途时以最后那次为准：已加载的马上会被它换掉
    const auto last = std::find_if(m_tasks.rbegin(), m_tasks.rend(), [](const Task& t) { return t.load; });
    if (last != m_tasks.rend()) {
        if (m_models.same(config, last->config)) {
            LOG_DEBUG("Model load already in flight, waiting for it.");
            return true;
        }
    } else if (m_loaded && m_models.same(config, *m_loaded)) {
        LOG_DEBUG("The model has been loaded.");
        return false;
    }
    loadModelAsync(config, true);
    return true;
}

void EngineRecognizer::loadModelAsync(const AppConfig& config, bool isReload)
{
    m_voiceThreshold = config.audio.voiceThreshold;
    Task task;
    task.load = true;
    task.config = config;
    task.isReload = isReload;
    m_tasks.enqueue(std::move(task));
    m_haltedConfig.reset();   // 用户重新开始录音或换了模型：不等冷却，马上再试
    pump();
}

void EngineRecognizer::transcribeAsync(const QByteArray& pcmData, int sampleRate, std::optional<QString> hotwords)
{
    if (pcmData.isEmpty()) return;
    // 停下来之后隔一阵再试：正在录音的人不必停止再开始
    if (m_haltedConfig && nowMs() - m_haltedAt >= kCrashWindowMs) {
        LOG_INFO("Retrying the recognition engine after the cool-down");
        m_loaded = std::exchange(m_haltedConfig, std::nullopt);
        m_needRestore = true;
    }
    Task task;
    task.pcm = pcmData;
    task.sampleRate = sampleRate;
    task.hotwords = std::move(hotwords);
    m_tasks.enqueue(std::move(task));
    pump();
}

void EngineRecognizer::pump()
{
    if (m_sent != 0) return;
    const bool frontLoads = !m_tasks.isEmpty() && m_tasks.head().load;
    // 重启后先把原来的模型装回去；队首本来就是加载时由它决定用哪个
    if (m_needRestore && m_loaded && !frontLoads) {
        m_restoring = true;
        sendLoad(*m_loaded, true);
        return;
    }
    if (m_tasks.isEmpty()) return;
    Task& task = m_tasks.head();
    if (task.load) {
        sendLoad(task.config, task.isReload);
        return;
    }
    // 没有可用的模型：不必为了报一句失败启动引擎
    if (!m_loaded) {
        const QString error = m_haltedConfig ? QStringLiteral("识别引擎多次出错，已暂停识别")
                                             : QStringLiteral("模型尚未加载初始化");
        LOG_WARN("Local transcription failed: model not loaded");
        // 调用方可能还没记下这一句，下一轮事件再回结果
        m_sent = ++m_nextId;
        QMetaObject::invokeMethod(this, [this, id = m_sent, error]() {
            if (m_sent != id) return;
            m_sent = 0;
            failTranscription(error);
            pump();
        }, Qt::QueuedConnection);
        return;
    }
    Message m;
    m.type = Type::Transcribe;
    m.sampleRate = task.sampleRate;
    m.utteranceHotwords = task.hotwords;
    m.voiceThreshold = m_voiceThreshold;
    m.audio = task.pcm;
    const int limit = transcribeLimitSec(task.pcm.size(), task.sampleRate);
    dispatch(std::move(m), limit);
}

void EngineRecognizer::sendLoad(const AppConfig& config, bool isReload)
{
    if (m_punctCrashed && !m_models.punctBroken()) m_punctCrashed = false;   // 重新下载好了
    m_stage.clear();
    Message m;
    m.type = Type::Load;
    EngineProtocol::setConfig(m, config);
    m.isReload = isReload;
    m.usePunctuation = !m_punctCrashed;
    dispatch(std::move(m), kLoadLimitSec);
}

void EngineRecognizer::dispatch(Message message, int limitSec)
{
    message.id = ++m_nextId;
    m_sent = message.id;
    m_silentSec = 0;
    m_taskSec = 0;
    m_taskLimitSec = limitSec;
    m_watchdog->start();
    if (!m_running) {
        m_running = true;
        startEngine();
        if (m_sent != message.id) return;   // 没启动起来，已经收过尾了
    }
    send(message);
}

void EngineRecognizer::onMessage(const Message& m)
{
    m_silentSec = 0;
    switch (m.type) {
    case Type::Ready:
        if (m.version != EngineProtocol::kVersion)
            onEngineUnusable(QString("protocol version %1, expected %2").arg(m.version).arg(EngineProtocol::kVersion));
        return;
    case Type::Log:
        Logger::instance().log(m.level, m.text);
        return;
    case Type::Stage:
        m_stage = m.repoId;
        m_earlyDeaths = 0;
        m_taskSec = 0;
        return;
    case Type::Progress:
        m_taskSec = 0;
        return;
    case Type::PunctChecked:
        if (m.ok) m_loadCrashes.remove(m_models.punctRepoId);
        if (m_models.punctLoadFinished(m.ok)) {
            const auto notice = ModelLoadCheck::punctFailureNotice();
            emit loadFailed(notice.title, notice.cause);
        }
        return;
    case Type::LoadProblem: {
        const std::optional<AppConfig> config = m_restoring ? m_loaded
            : m_tasks.isEmpty() ? std::nullopt : std::optional<AppConfig>(m_tasks.head().config);
        if (!config) return;
        const auto notice = m_models.loadNotice(*config, m.repoId, m.cudaFailed);
        emit loadFailed(notice.title, notice.cause);
        return;
    }
    case Type::Provider:
        emit loadProviderResolved(m.provider);
        return;
    case Type::LoadDone:
        if (m.id == m_sent) onLoadDone(m);
        return;
    case Type::Result: {
        if (m.id != m_sent || m_restoring || m_tasks.isEmpty()) return;
        m_sent = 0;
        m_lossesInARow = 0;
        m_tasks.dequeue();
        emit utteranceTranscribed(m.ok, m.text, m.error, m.ok ? m.language : QString());
        pump();
        if (!m_sent) m_watchdog->stop();
        return;
    }
    default:
        return;
    }
}

void EngineRecognizer::onLoadDone(const Message& m)
{
    const bool restoring = std::exchange(m_restoring, false);
    m_sent = 0;
    m_needRestore = false;
    m_stage.clear();
    m_earlyDeaths = 0;
    // 补装成功不算：同一句可能马上又把它弄崩
    if (!restoring) m_lossesInARow = 0;
    if (!m.ok) {
        // 没有模型可用，引擎留着也只是占内存（读到一半的坏模型占上百 MB）
        m_loaded.reset();
        m_running = false;
        killEngine();
    } else {
        for (const QString& repo : m.repoIds) m_loadCrashes.remove(repo);
        m_loadedRepos = m.repoIds;
        if (!restoring && (m.changed || !m_loaded)) m_loaded = m_tasks.head().config;
    }
    m_streamHotwords = m.ok && m.streamHotwords;
    if (restoring) {
        LOG_INFO(QString("Recognition engine restarted, model %1").arg(m.ok ? "restored" : "could not be restored"));
        armIdleTimer();
        pump();
    } else {
        finishLoad();
    }
    if (!m_sent) m_watchdog->stop();
}

// 队首的加载有结果了：先出队再通知，界面据 loadPending 判断后面还有没有
void EngineRecognizer::finishLoad()
{
    m_tasks.dequeue();
    armIdleTimer();
    // 先接着派活再通知：处理通知的人可能又提交新任务或卸载
    pump();
    emit modelLoadFinished(isModelLoaded());
}

void EngineRecognizer::failTranscription(const QString& error)
{
    m_tasks.dequeue();
    emit utteranceTranscribed(false, {}, error, {});
}

// 引擎进程没了。没得到结果的那一件重做，但同一件事弄崩两次就放弃它，短时间崩三次就整个停下
void EngineRecognizer::onEngineGone(const QString& reason)
{
    if (!m_running) return;
    const quint64 sent = std::exchange(m_sent, 0);
    const bool restoring = std::exchange(m_restoring, false);
    m_running = false;
    m_reader = {};
    m_watchdog->stop();
    m_needRestore = m_loaded.has_value();

    const bool loading = sent && (restoring || m_tasks.head().load);
    if (sent) ++m_lossesInARow;
    LOG_ERROR(QString("Recognition engine stopped (%1) while %2").arg(reason,
        !sent ? QStringLiteral("idle") : loading ? QString("loading %1").arg(m_stage) : QStringLiteral("transcribing")));

    const qint64 now = nowMs();
    m_crashTimes.append(now);
    m_crashTimes.removeIf([now](qint64 t) { return now - t >= kCrashWindowMs; });

    // 还没开始读模型就没了：引擎程序本身有问题（文件缺失、签名不对），怪不到模型头上
    if (loading && m_stage.isEmpty() && ++m_earlyDeaths >= kMaxTaskFailures) {
        haltUnusable();
        return;
    }
    // 先判断要不要停：停下时只提示一次，并且要记住原来的设置，过一阵才能再试
    if (m_crashTimes.size() >= kMaxCrashes || m_lossesInARow >= kMaxCrashes) {
        halt(QStringLiteral("本地识别已暂停"),
             QStringLiteral("识别引擎连续出错。软件其它功能不受影响，重新开始录音会再试一次；仍然不行请换一个识别模型"),
             QStringLiteral("识别引擎多次出错，已暂停识别"));
        return;
    }
    if (loading) {
        onLoadCrashed(restoring);
    } else if (sent && ++m_tasks.head().failures >= kMaxTaskFailures) {
        LOG_ERROR(QString("Utterance skipped: it stopped the engine %1 times (%2 bytes)")
                      .arg(kMaxTaskFailures).arg(m_tasks.head().pcm.size()));
        failTranscription(QStringLiteral("这一句两次让识别引擎出错，已跳过"));
    }
    pump();
}

void EngineRecognizer::onLoadCrashed(bool restoring)
{
    const QString repo = std::exchange(m_stage, QString());
    if (repo.isEmpty() || ++m_loadCrashes[repo] < kMaxTaskFailures) return;
    m_loadCrashes.remove(repo);
    // 找到是谁弄崩的、也不会再用它了，前面几次不再算数
    m_crashTimes.clear();
    m_lossesInARow = 0;

    if (!repo.isEmpty() && repo == m_models.punctRepoId) {
        // 标点不是必需的：不带它再加载
        m_punctCrashed = true;
        if (m_models.punctLoadFinished(false)) {
            const auto notice = ModelLoadCheck::punctFailureNotice();
            emit loadFailed(notice.title, notice.cause);
        }
        return;
    }
    // 先改好状态再通知：处理通知的人可能马上卸载或换模型。
    // 补装时队首可能是用户刚选的另一个模型，那一件不能动
    const AppConfig failed = restoring ? *m_loaded : m_tasks.dequeue().config;
    m_loaded.reset();
    m_needRestore = false;
    const auto notice = m_models.loadNotice(failed, repo, false);
    emit loadFailed(notice.title, notice.cause);
    if (!restoring) {
        emit loadProviderResolved({ repo, GpuProvider::Unknown, false, false });
        pump();
        emit modelLoadFinished(isModelLoaded());
    }
}

void EngineRecognizer::onEngineUnusable(const QString& reason)
{
    if (!m_running) return;
    LOG_ERROR(QString("Recognition engine cannot be used: %1 (%2)").arg(reason, m_enginePath));
    m_running = false;
    m_sent = 0;
    m_restoring = false;
    killEngine();
    haltUnusable();
}

void EngineRecognizer::haltUnusable()
{
    halt(QStringLiteral("本地识别无法启动"), QStringLiteral("识别引擎程序打不开，请重启软件；仍然不行请重新安装"),
         QStringLiteral("识别引擎无法启动"));
}

void EngineRecognizer::halt(const QString& title, const QString& cause, const QString& taskError)
{
    stopEngine();
    std::optional<AppConfig> config = std::exchange(m_loaded, std::nullopt);
    bool loadDropped = false;
    // 每一句都要有结果，否则会挡住后面所有结果
    const QQueue<Task> dropped = std::exchange(m_tasks, {});
    for (const Task& task : dropped) {
        if (!task.load) continue;
        loadDropped = true;
        config = task.config;
    }
    m_crashTimes.clear();
    m_loadCrashes.clear();
    m_earlyDeaths = 0;
    m_lossesInARow = 0;
    m_haltedConfig = config;
    m_haltedAt = nowMs();
    emit loadFailed(title, cause);
    for (const Task& task : dropped)
        if (!task.load) emit utteranceTranscribed(false, {}, taskError, {});
    if (loadDropped) emit modelLoadFinished(false);
}

void EngineRecognizer::stopEngine()
{
    m_sent = 0;
    m_restoring = false;
    m_needRestore = false;
    m_streamHotwords = false;
    m_watchdog->stop();
    m_reader = {};
    if (std::exchange(m_running, false)) killEngine();
}

// 结束引擎进程，内存全部还给系统：在进程里释放模型，还有约 300 MB 收不回来
void EngineRecognizer::unloadModel()
{
    m_idleTimer->stop();
    stopEngine();
    m_loaded.reset();
    m_haltedConfig.reset();
    const QQueue<Task> dropped = std::exchange(m_tasks, {});
    for (const Task& task : dropped)
        if (!task.load) emit utteranceTranscribed(false, {}, QStringLiteral("模型已卸载"), {});
    LOG_INFO("Unload succeeded");
}

void EngineRecognizer::tick()
{
    if (!m_running || !m_sent) return;
    ++m_silentSec;
    ++m_taskSec;
    // 按次数而不按钟表算：电脑睡眠期间不计时，醒来不会误判
    if (m_silentSec > kSilentLimitSec || m_taskSec > m_taskLimitSec) {
        const QString reason = m_silentSec > kSilentLimitSec ? QString("no reply for %1 s").arg(m_silentSec)
                                                             : QString("task running for %1 s").arg(m_taskSec);
        killEngine();
        onEngineGone(reason);
        return;
    }
    if (m_silentSec % kPingEverySec == 0) {
        Message ping;
        ping.type = Type::Ping;
        send(ping);
    }
}

void EngineRecognizer::pauseIdleTimer()
{
    m_idlePaused = true;
    m_idleTimer->stop();
}

void EngineRecognizer::resumeIdleTimer()
{
    m_idlePaused = false;
    m_idleTimer->start();
}

// 录音、文件转录期间不能计时，否则长任务会被空闲卸载打断
void EngineRecognizer::armIdleTimer()
{
    if (!m_idlePaused && m_loaded) m_idleTimer->start();
}

void EngineRecognizer::startEngine()
{
    auto* process = new QProcess(this);
    m_process = process;
    m_reader = {};
    process->setProgram(m_enginePath);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(AppPaths::kDataDirEnv, AppPaths::dataDir());
#ifdef Q_OS_MACOS
    // 加载模型时读文件、整理权重用过的内存，系统分配器释放后默认留着备用：SenseVoice 要多占约 220 MB，
    // 而且一直不还。省内存模式马上还给系统，识别速度没有差别。只能在进程启动前经环境变量打开
    env.insert(QStringLiteral("MallocSpaceEfficient"), QStringLiteral("1"));
#endif
    process->setProcessEnvironment(env);
    // sherpa 的报错只走 stderr，和以前一样落进 voice_ime.stderr.log
    process->setProcessChannelMode(QProcess::ForwardedErrorChannel);

    connect(process, &QProcess::readyReadStandardOutput, this, [this, process]() {
        m_reader.append(process->readAllStandardOutput());
        // 处理消息时可能结束这个进程、换上新的，那之后剩下的都不算数
        while (m_process == process) {
            const std::optional<Message> message = m_reader.next();
            if (!message) break;
            onMessage(*message);
        }
        if (m_process == process && m_reader.broken()) {
            killEngine();
            onEngineGone(QStringLiteral("unreadable output"));
        }
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || m_process != process) return;
        m_process = nullptr;
        process->deleteLater();
        onEngineUnusable(process->errorString());
    });
    connect(process, &QProcess::finished, this, [this, process](int code, QProcess::ExitStatus status) {
        if (m_process != process) return;
        m_process = nullptr;
        process->deleteLater();
        onEngineGone(status == QProcess::CrashExit ? QString("signal %1").arg(code) : QString("exit code %1").arg(code));
    });
    process->start();
}

void EngineRecognizer::send(const Message& message)
{
    if (!m_process) return;
    m_process->write(EngineProtocol::encodeHead(message));
    if (!message.audio.isEmpty()) m_process->write(message.audio);
}

void EngineRecognizer::killEngine()
{
    QProcess* process = m_process;
    m_process = nullptr;
    if (!process) return;
    process->disconnect(this);
    // 等它真的结束再删对象：运行中直接删，QProcess 会阻塞等待
    connect(process, &QProcess::finished, process, &QObject::deleteLater);
    process->kill();
    if (process->state() == QProcess::NotRunning) process->deleteLater();
}
