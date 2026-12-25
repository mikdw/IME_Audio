#include "DedicatedOllama.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTcpServer>
#include <QThread>
#include <QUrl>
#include <algorithm>
#include <memory>
#include <utility>

#include "services/textpolish/OpenAiProvider.h"
#include "services/textpolish/TextPolishPrompts.h"
#include "utils/Logger.h"
#include "utils/ProcessGroup.h"
#include "utils/ReplyLog.h"

namespace {
constexpr int kPollIntervalMs = 50;
constexpr int kKillWaitMs = 1000;
constexpr int kCreateTimeoutMs = 60000;
constexpr int kMaxFailures = 3;
constexpr int kShaPrefix = 16;
const QString kVariantPrefix = QStringLiteral("imeaudio/text-only:");

struct Modelfile {
    QStringList directives;   // 三引号之外的指令名
    QStringList shas;         // 按顺序：每个指向 blobs 的 FROM
    QString modelsDir;        // 第一个 FROM 所在的模型目录
    QString mainBlob;         // 第一个 FROM 的完整路径
};

Modelfile parseModelfile(const QString& text) {
    static const QRegularExpression kBlob(QStringLiteral("^(.+)[/\\\\]blobs[/\\\\]sha256-([0-9a-f]{64})$"));
    static const QRegularExpression kSpace(QStringLiteral("\\s+"));
    Modelfile result;
    bool quoted = false;
    bool firstFrom = true;
    for (const QString& raw : text.split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        // 不能用 QString::count：它会数重叠的，模板以引号结尾时（""""）多数一次，后面的指令就漏看了
        const bool toggles = line.split(QLatin1String("\"\"\"")).size() % 2 == 0;
        if (quoted) {
            if (toggles) quoted = false;
            continue;
        }
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
        quoted = toggles;
        const QString directive = line.section(kSpace, 0, 0).toUpper();
        result.directives << directive;
        if (directive != QLatin1String("FROM")) continue;
        const QString path = line.mid(directive.size()).trimmed();
        const auto match = kBlob.match(path);
        if (match.hasMatch()) {
            result.shas << match.captured(2);
            if (firstFrom) {
                result.modelsDir = match.captured(1);
                result.mainBlob = path;
            }
        }
        firstFrom = false;
    }
    return result;
}

// 只有"主模型 + 看图部件 + 模板"这种结构能原样拆出纯文字版；带参数、系统提示词等的拆了会改变译文
bool isSplittable(const QJsonObject& show) {
    if (show.value("projector_info").toObject().isEmpty()) return false;
    if (!show.value("parameters").toString().isEmpty() || !show.value("system").toString().isEmpty()) return false;
    const Modelfile file = parseModelfile(show.value("modelfile").toString());
    const auto from = file.directives.count(QStringLiteral("FROM"));
    return from == 2 && file.shas.size() == 2 && !file.mainBlob.isEmpty()
        && from + file.directives.count(QStringLiteral("TEMPLATE")) == file.directives.size();
}

QString architecture(const QJsonObject& show) {
    return show.value("model_info").toObject().value("general.architecture").toString();
}

int httpStatus(QNetworkReply* reply) {
    return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
}

QJsonObject jsonOf(QNetworkReply* reply) {
    return QJsonDocument::fromJson(reply->readAll()).object();
}

// 随机挑而不是让系统分配：系统会把刚放掉的端口接着分给下一个程序，从这里关掉到服务监听之间容易被抢走
int freePort() {
    QTcpServer server;
    for (int i = 0; i < 20; ++i) {
        const int port = QRandomGenerator::global()->bounded(49152, 65536);
        if (server.listen(QHostAddress::LocalHost, quint16(port))) return port;
    }
    return server.listen(QHostAddress::LocalHost) ? server.serverPort() : 0;
}

QString servedKey(quint64 generation, const QString& servedModel) {
    return QStringLiteral("%1:%2").arg(generation).arg(servedModel);
}
}

DedicatedOllama::DedicatedOllama(Options options, QObject* parent)
    : QObject(parent), m_manager(new QNetworkAccessManager(this)), m_options(std::move(options)) {
    m_startTimer.setSingleShot(true);
    connect(&m_startTimer, &QTimer::timeout, this, [this]() {
        failGeneration(QStringLiteral("start timed out after %1 ms").arg(m_options.startTimeoutMs));
    });
    m_silenceTimer.setSingleShot(true);
    connect(&m_silenceTimer, &QTimer::timeout, this, &DedicatedOllama::checkSilence);
    cleanUpLeftover();
}

DedicatedOllama::~DedicatedOllama() {
    // 正在退出：不再回调，免得调用方在析构途中又发请求
    m_queue.clear();
    m_jobActive = false;
    stop();
}

qint64 DedicatedOllama::processId() const {
    return m_process ? m_pid : 0;
}

QString DedicatedOllama::serviceUrl() const {
    return QStringLiteral("http://127.0.0.1:%1/").arg(m_port);
}

// ---------------------------------------------------------------- 解析

void DedicatedOllama::resolve(const QString& customUrl, const QString& model, ResolveCallback done) {
    m_queue.append({ customUrl, model, std::move(done) });
    pump();
}

DedicatedOllama::Key DedicatedOllama::keyFor(const QString& customUrl, const QString& model) const {
    return { OpenAiProvider::ollamaBaseUrl(customUrl.trimmed().isEmpty() ? m_options.defaultUrl : customUrl), model };
}

void DedicatedOllama::pump() {
    // 同一时间只解析一个：启动只发生一次，回调顺序与到达顺序一致。缓存命中的不用排队
    for (int i = 0; i < m_queue.size();) {
        const Request& request = m_queue.at(i);
        const Key key = keyFor(request.customUrl, request.model);
        const QString& base = key.first;
        const bool unusable = m_options.cliPath.isEmpty() || gaveUp(key)
            || !OpenAiProvider::isLocalOllamaUrl(base) || m_foreignUrls.contains(base);
        const auto cached = m_cache.constFind(key);
        if (unusable || cached != m_cache.constEnd()) {
            const Request ready = m_queue.takeAt(i);
            ready.done(unusable ? Endpoint{ ready.customUrl, ready.model, 0 } : Endpoint(*cached));
            i = 0;   // 回调里队列可能变了
            continue;
        }
        if (m_jobActive) {
            ++i;
            continue;
        }
        m_jobActive = true;
        m_jobOnService = false;
        ++m_jobSeq;
        m_jobEpoch = m_epoch;
        m_job = m_queue.takeAt(i);
        m_jobKey = key;
        probeUser();
        return;
    }
}

QNetworkReply* DedicatedOllama::post(const QString& baseUrl, const char* path, const QJsonObject& body, int timeoutMs) {
    QNetworkRequest req(QUrl(baseUrl + QLatin1String(path)));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setTransferTimeout(timeoutMs);
    return m_manager->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
}

void DedicatedOllama::jobPost(const QString& baseUrl, const char* path, const QJsonObject& body, int timeoutMs,
                              ReplyHandler handler) {
    QNetworkReply* reply = post(baseUrl, path, body, timeoutMs);
    connect(reply, &QNetworkReply::finished, this, [this, reply, seq = m_jobSeq, handler = std::move(handler)]() {
        reply->deleteLater();
        if (m_jobActive && seq == m_jobSeq) handler(reply);
    });
}

void DedicatedOllama::probeUser() {
    jobPost(m_jobKey.first, "api/show", { {"model", m_job.model} }, m_options.probeTimeoutMs, [this](QNetworkReply* reply) {
        if (reply->error() == QNetworkReply::NoError) {
            const Modelfile file = parseModelfile(jsonOf(reply).value("modelfile").toString());
            if (file.mainBlob.isEmpty()) {
                // 云端模型没有本地文件。记住结论：这个查询可能要走外网，不能每句都等一次
                if (m_jobEpoch == m_epoch) m_cache.insert(m_jobKey, { m_job.customUrl, m_job.model, 0 });
                finishOnUser();
                return;
            }
            if (!QFileInfo::exists(file.mainBlob)) {
                LOG_INFO(QString("Dedicated Ollama not used: models of %1 are not on this machine").arg(m_jobKey.first));
                m_foreignUrls.insert(m_jobKey.first);
                finishOnUser();
                return;
            }
            useService(file.modelsDir);
            return;
        }
        const QUrl url(m_jobKey.first);
        const QUrl fallback(OpenAiProvider::ollamaBaseUrl(m_options.defaultUrl));
        const bool isDefault = OpenAiProvider::isLocalOllamaUrl(m_options.defaultUrl) && url.port(80) == fallback.port(80);
        // 只有确实没人监听才算"没开"；端口转发到别处、只是回得慢的，不能擅自换成本机的模型
        if (isDefault && reply->error() == QNetworkReply::ConnectionRefusedError) useService({});   // 用默认的模型目录
        else if (httpStatus(reply) == 0) {
            // 总不回应就别再问了，免得每句都白等
            if (reply->error() == QNetworkReply::TimeoutError || reply->error() == QNetworkReply::OperationCanceledError)
                countFailure(m_jobKey);
            fallBackToUser();
        } else {
            finishOnUser();   // 服务在但没有这个模型：照旧发给它，错误提示保持原样
        }
    });
}

void DedicatedOllama::useService(const QString& modelsDir) {
    if (gaveUp(m_jobKey)) {   // 询问用户的 Ollama 期间可能又失败了一次
        finishOnUser();
        return;
    }
    m_jobOnService = true;
    m_jobUserHasModel = !modelsDir.isEmpty();
    if (m_process && m_ready && (modelsDir.isEmpty() || modelsDir == m_modelsDir)) {
        inspectModel();
        return;
    }
    if (waitingForUser()) {
        // 用户的 Ollama 正在加载模型：这时起服务，两份大模型会同时占内存，还卸不掉那一份，先都走那边
        fallBackToUser();
        return;
    }
    if (m_process) retire();   // 模型目录变了，换一个；不算失败
    startService(modelsDir);
}

void DedicatedOllama::inspectModel() {
    // 时限按启动放宽：冷盘上读模型头信息可能要几秒，不该因此判定服务坏了
    jobPost(serviceUrl(), "api/show", { {"model", m_job.model} }, m_options.startTimeoutMs, [this](QNetworkReply* reply) {
        if (reply->error() != QNetworkReply::NoError) {
            // 用户那边有、这边却查不了：总这样就放弃，否则每句都要那边重新加载再卸载。
            // 用户的 Ollama 没开时不知道装没装，找不到不能算。没有回应一律记在这个模型头上，
            // 记给服务会被另一个模型的成功清零，反复重启下去
            const bool silent = httpStatus(reply) == 0;
            if (silent || m_jobUserHasModel) countFailure(m_jobKey);
            if (silent) restartLater(QStringLiteral("show failed: %1").arg(reply->errorString()));
            else fallBackToUser();
            return;
        }
        const QJsonObject show = jsonOf(reply);
        if (!TextPolishPrompts::isTranslationModel(m_job.model) || !isSplittable(show)) {
            finishOnService(m_job.model);
            return;
        }
        findVariant(show, parseModelfile(show.value("modelfile").toString()).shas.first());
    });
}

void DedicatedOllama::findVariant(const QJsonObject& original, const QString& sha) {
    // 名字跟着文件内容走：原模型更新后自然换一个新的
    const QString name = kVariantPrefix + sha.left(kShaPrefix);
    jobPost(serviceUrl(), "api/show", { {"model", name} }, m_options.startTimeoutMs,
            [this, original, sha, name](QNetworkReply* reply) {
        if (httpStatus(reply) == 404) {
            createVariant(original, sha);
            return;
        }
        // 已有的对不上也不删：可能是另一个共用主模型文件、模板不同的翻译模型在用
        const bool usable = reply->error() == QNetworkReply::NoError && sameModel(original, jsonOf(reply), sha);
        finishOnService(usable ? name : m_job.model);
    });
}

void DedicatedOllama::createVariant(const QJsonObject& original, const QString& sha) {
    const QString name = kVariantPrefix + sha.left(kShaPrefix);
    const QJsonObject body{
        {"model", name},
        {"files", QJsonObject{ {"model.gguf", QStringLiteral("sha256:") + sha} }},
        {"stream", false},
    };
    jobPost(serviceUrl(), "api/create", body, kCreateTimeoutMs, [this, original, sha, name](QNetworkReply* reply) {
        if (reply->error() != QNetworkReply::NoError) {
            LOG_WARN(QString("Text-only model not created, using %1: %2").arg(m_job.model, replyLogText(reply)));
            finishOnService(m_job.model);
            return;
        }
        jobPost(serviceUrl(), "api/show", { {"model", name} }, m_options.startTimeoutMs,
                [this, original, sha, name](QNetworkReply* shown) {
            if (shown->error() == QNetworkReply::NoError && sameModel(original, jsonOf(shown), sha)) {
                finishOnService(name);
                return;
            }
            LOG_WARN(QString("Text-only model differs from %1, removing it").arg(m_job.model));
            deleteModel(serviceUrl(), name);
            finishOnService(m_job.model);
        });
    });
}

// 除了少看图部件，其余都得一样，译文才会一样。Ollama 会给某些架构自动加上 RENDERER / PARSER 等指令，
// 那样同一个模板拼出的提示词也不同，所以多出任何指令都不算
bool DedicatedOllama::sameModel(const QJsonObject& original, const QJsonObject& variant, const QString& sha) {
    const Modelfile file = parseModelfile(variant.value("modelfile").toString());
    const auto known = file.directives.count(QStringLiteral("FROM")) + file.directives.count(QStringLiteral("TEMPLATE"));
    if (file.shas != QStringList{ sha } || known != file.directives.size()) return false;
    for (const char* field : { "template", "parameters", "system" })
        if (variant.value(QLatin1String(field)).toString() != original.value(QLatin1String(field)).toString()) return false;
    return architecture(variant) == architecture(original) && variant.value("projector_info").toObject().isEmpty();
}

void DedicatedOllama::finishOnService(const QString& servedModel) {
    const Endpoint endpoint{ serviceUrl(), servedModel, m_generation };
    if (m_jobEpoch == m_epoch) m_cache.insert(m_jobKey, endpoint);
    m_served[servedKey(m_generation, servedModel)].insert(m_jobKey);
    LOG_INFO(QString("Dedicated Ollama serves %1 (text-only=%2)")
                 .arg(m_job.model, isTextOnlyVariant(servedModel) ? QStringLiteral("yes") : QStringLiteral("no")));
    finishJob(endpoint);
}

void DedicatedOllama::finishOnUser() {
    finishJob({ m_job.customUrl, m_job.model, 0 });
}

// 这个模型本该由专用服务处理：记下来，恢复后让用户的 Ollama 卸载它
void DedicatedOllama::fallBackToUser() {
    noteFallback(m_jobKey);
    finishOnUser();
}

void DedicatedOllama::finishJob(const Endpoint& endpoint) {
    // 同一模型在等的请求拿同一个结果，不各自重试启动
    QList<Request> waiting{ std::exchange(m_job, {}) };
    for (int i = 0; i < m_queue.size();) {
        if (m_queue.at(i).customUrl == waiting.first().customUrl && m_queue.at(i).model == waiting.first().model)
            waiting << m_queue.takeAt(i);
        else
            ++i;
    }
    m_jobActive = false;
    for (const Request& request : std::as_const(waiting))
        request.done(endpoint.generation == 0 ? Endpoint{ request.customUrl, request.model, 0 } : endpoint);
    pump();
}

// ---------------------------------------------------------------- 进程

void DedicatedOllama::startService(const QString& modelsDir) {
    m_port = freePort();
    m_modelsDir = modelsDir;
    m_ready = false;
    m_pid = 0;
    m_startTime = -1;
    ++m_generation;

    auto* process = new QProcess(this);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("OLLAMA_HOST"), QStringLiteral("127.0.0.1:%1").arg(m_port));
    env.insert(QStringLiteral("LLAMA_ARG_CACHE_RAM"), QStringLiteral("0"));
    // 和用户的 Ollama 共用模型目录，启动时不能去清理里面的文件
    env.insert(QStringLiteral("OLLAMA_NOPRUNE"), QStringLiteral("1"));
    if (!modelsDir.isEmpty()) env.insert(QStringLiteral("OLLAMA_MODELS"), QDir::toNativeSeparators(modelsDir));
    process->setProcessEnvironment(env);
    process->setStandardInputFile(QProcess::nullDevice());
    process->setStandardOutputFile(QProcess::nullDevice());
    process->setStandardErrorFile(QProcess::nullDevice());
    startAsGroupLeader(*process);
    connect(process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        failGeneration(QStringLiteral("process exited (code=%1, crashed=%2)").arg(code).arg(status == QProcess::CrashExit));
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            failGeneration(QStringLiteral("failed to start: %1").arg(process->errorString()));
    });

    m_process = process;
    m_startClock.start();
    m_startTimer.start(m_options.startTimeoutMs);
    process->start(m_options.cliPath, { QStringLiteral("serve") });
    if (m_process != process) return;   // 启动当场失败

    m_pid = process->processId();
    m_startTime = processStartTime(m_pid);
    QFile state(m_options.stateFile);
    if (m_startTime >= 0 && state.open(QIODevice::WriteOnly | QIODevice::Truncate))
        state.write(QByteArray::number(m_pid) + ' ' + QByteArray::number(m_startTime));
    pollVersion(m_generation);
}

void DedicatedOllama::pollVersion(quint64 generation) {
    if (generation != m_generation || !m_process || m_ready) return;
    QNetworkRequest req(QUrl(serviceUrl() + QStringLiteral("api/version")));
    req.setTransferTimeout(m_options.probeTimeoutMs);
    QNetworkReply* reply = m_manager->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation]() {
        reply->deleteLater();
        if (generation != m_generation || !m_process || m_ready) return;
        if (reply->error() != QNetworkReply::NoError) {
            QTimer::singleShot(kPollIntervalMs, this, [this, generation]() { pollVersion(generation); });
            return;
        }
        m_ready = true;
        m_startTimer.stop();
        LOG_INFO(QString("Dedicated Ollama ready: port=%1, pid=%2, %3 ms").arg(m_port).arg(m_pid).arg(m_startClock.elapsed()));
        unloadFellBack();
        if (m_jobActive && m_jobOnService) inspectModel();
    });
}

void DedicatedOllama::requestSent(const Endpoint& endpoint) {
    if (!m_process || endpoint.generation != m_generation) return;
    Pending& pending = m_pending[endpoint.servedModel];
    if (pending.count++ == 0) pending.deadline.setRemainingTime(m_options.silenceTimeoutMs);
    armSilenceTimer();
}

// 定到最早的那个时限
void DedicatedOllama::armSilenceTimer() {
    if (m_pending.isEmpty()) {
        m_silenceTimer.stop();
        return;
    }
    const auto first = std::min_element(m_pending.cbegin(), m_pending.cend(),
                                        [](const Pending& a, const Pending& b) { return a.deadline < b.deadline; });
    m_silenceTimer.start(int(first->deadline.remainingTime()));
}

void DedicatedOllama::checkSilence() {
    QStringList hung;
    for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it)
        if (it->deadline.hasExpired()) hung << it.key();
    if (hung.isEmpty()) {   // 定时器可能略早触发
        armSilenceTimer();
        return;
    }
    // 记在挂住的模型头上：记给服务的话，会被另一个模型的成功清零，反复重启下去
    for (const QString& model : std::as_const(hung))
        for (const Key& key : m_served.value(servedKey(m_generation, model))) countFailure(key);
    restartLater(QStringLiteral("no answer for %1 ms: %2").arg(m_options.silenceTimeoutMs).arg(hung.join(", ")));
}

void DedicatedOllama::reportResult(const Endpoint& endpoint, bool ok, int httpStatus) {
    if (endpoint.generation == 0) return;
    const QSet<Key> keys = m_served.value(servedKey(endpoint.generation, endpoint.servedModel));
    // 过期那一代的失败也要记：它同样会改走用户的 Ollama
    if (!ok) for (const Key& key : keys) noteFallback(key);
    if (!m_process || endpoint.generation != m_generation) return;

    // 答了一句就是有进展，重新计时
    const auto pending = m_pending.find(endpoint.servedModel);
    const bool othersWaiting = pending != m_pending.end() && --pending->count > 0;
    if (othersWaiting) pending->deadline.setRemainingTime(m_options.silenceTimeoutMs);
    else m_pending.remove(endpoint.servedModel);
    armSilenceTimer();

    if (ok) {
        m_failures.remove({});
        for (const Key& key : keys) m_failures.remove(key);
        unloadFellBack();
        return;
    }
    // 4xx 是这一句不被接受，服务本身没坏，不能连累其他句子。404 除外：纯文字版被用户删了，要重新解析
    const bool rejected = httpStatus >= 400 && httpStatus < 500 && httpStatus != 404;
    if (rejected && othersWaiting) return;   // 同时发出的一批只算一次
    for (const Key& key : keys) countFailure(key);
    if (!rejected) restartLater(QStringLiteral("request failed (HTTP %1)").arg(httpStatus));
}

void DedicatedOllama::noteFallback(const Key& key) {
    if (m_fellBack.contains(key)) return;
    m_fellBack[key].since.start();
}

void DedicatedOllama::userRequestStarted(const QString& customUrl, const QString& model) {
    ++m_userInFlight[keyFor(customUrl, model)];
}

void DedicatedOllama::userRequestFinished(const QString& customUrl, const QString& model) {
    const Key key = keyFor(customUrl, model);
    if (--m_userInFlight[key] <= 0) m_userInFlight.remove(key);
    const auto it = m_fellBack.find(key);
    if (it == m_fellBack.end()) return;
    it->answered = true;
    if (m_ready) unloadFellBack();
}

// 只等它答出第一句，不等所有句子：句子一直接得上时，那边永远闲不下来，就再也回不到专用服务了
bool DedicatedOllama::waitingForUser() const {
    return std::any_of(m_fellBack.cbegin(), m_fellBack.cend(), [this](const Fallback& fallback) {
        return !fallback.answered && fallback.since.elapsed() < m_options.fallbackWaitMs;
    });
}

// 服务本身的问题：起不来、中途退出
void DedicatedOllama::failGeneration(const QString& reason) {
    if (!m_process) return;
    countFailure({});
    restartLater(reason);
}

// 按模型分开记：一个模型总失败时，不能因为另一个总成功就反复重启下去
void DedicatedOllama::countFailure(const Key& key) {
    if (++m_failures[key] != kMaxFailures) return;
    LOG_WARN(QString("Dedicated Ollama disabled for this run after repeated failures: %1")
                 .arg(key.second.isEmpty() ? QStringLiteral("all models") : key.second));
}

bool DedicatedOllama::gaveUp(const Key& key) const {
    return m_failures.value({}) >= kMaxFailures || m_failures.value(key) >= kMaxFailures;
}

void DedicatedOllama::restartLater(const QString& reason) {
    LOG_WARN(QString("Dedicated Ollama stopped: %1").arg(reason));
    retire();
    if (m_jobActive && m_jobOnService) fallBackToUser();
    else pump();
}

void DedicatedOllama::retire() {
    QProcess* process = std::exchange(m_process, nullptr);
    if (!process) return;
    m_startTimer.stop();
    m_silenceTimer.stop();
    m_pending.clear();
    m_ready = false;
    m_cache.clear();
    process->disconnect(this);
    if (m_pid > 0) {
        // 进程自己退出时也要发：llama-server 可能还在组里占着内存
        signalProcessGroup(m_pid, false);
        if (process->state() != QProcess::NotRunning) process->terminate();   // 子进程还没来得及自成一组
        m_retiring.append({ m_pid, m_startTime, process });
        QTimer::singleShot(m_options.killAfterMs, this, [this, pid = m_pid]() { reapRetired(pid); });
    }
    if (process->state() == QProcess::NotRunning) process->deleteLater();
    else connect(process, &QProcess::finished, process, &QObject::deleteLater);
}

// pid 可能已被别的进程复用：启动时刻对不上就不是我们的
bool DedicatedOllama::stillOurs(const Retired& entry) {
    const qint64 started = processStartTime(entry.pid);
    if (started >= 0 && started != entry.startTime) return false;
    return processGroupAlive(entry.pid);
}

bool DedicatedOllama::stillAlive(const Retired& entry) {
    return (entry.process && entry.process->state() != QProcess::NotRunning) || stillOurs(entry);
}

void DedicatedOllama::reapRetired(qint64 pid) {
    for (int i = m_retiring.size() - 1; i >= 0; --i) {
        const Retired& entry = m_retiring.at(i);
        if (entry.pid != pid) continue;
        if (stillAlive(entry)) {
            LOG_WARN(QString("Dedicated Ollama did not exit, killing process group %1").arg(pid));
            if (stillOurs(entry)) signalProcessGroup(pid, true);
            if (entry.process && entry.process->state() != QProcess::NotRunning) entry.process->kill();
        }
        m_retiring.removeAt(i);
    }
}

void DedicatedOllama::stop() {
    retire();
    const auto waitAll = [this](int ms) {
        QDeadlineTimer deadline(ms);
        while (std::any_of(m_retiring.cbegin(), m_retiring.cend(), &DedicatedOllama::stillAlive)) {
            if (deadline.hasExpired()) return;
            for (const Retired& entry : std::as_const(m_retiring)) {
                if (entry.process && entry.process->state() != QProcess::NotRunning) entry.process->waitForFinished(10);
            }
            QThread::msleep(10);
        }
    };
    if (!m_retiring.isEmpty()) {
        waitAll(m_options.killAfterMs);
        const QList<Retired> entries = m_retiring;
        for (const Retired& entry : entries) reapRetired(entry.pid);
        m_retiring = entries;
        waitAll(kKillWaitMs);
        m_retiring.clear();
    }
    QFile::remove(m_options.stateFile);

    // 还在等的请求改走用户的 Ollama（析构时队列已清空，不会回调）
    if (m_jobActive) {
        m_jobActive = false;
        m_queue.prepend(std::exchange(m_job, {}));
    }
    for (const Request& request : std::exchange(m_queue, {}))
        request.done({ request.customUrl, request.model, 0 });
}

// 上次没能正常退出（崩溃、被强制结束）时留下的服务
void DedicatedOllama::cleanUpLeftover() {
    QFile state(m_options.stateFile);
    if (!state.open(QIODevice::ReadOnly)) return;
    const QList<QByteArray> fields = state.readAll().simplified().split(' ');
    state.close();
    state.remove();
    const qint64 pid = fields.value(0).toLongLong();
    const qint64 recorded = fields.value(1).toLongLong();
    if (pid <= 1 || recorded <= 0) return;

    const qint64 started = processStartTime(pid);
    const bool leftover = started >= 0
        ? started == recorded
        : processGroupAlive(pid) && processGroupRuns(pid, QStringLiteral("llama-server"));
    if (!leftover) return;
    LOG_WARN(QString("Stopping dedicated Ollama left over from a previous run: pid=%1").arg(pid));
    signalProcessGroup(pid, false);
    m_retiring.append({ pid, recorded, nullptr });
    QTimer::singleShot(m_options.killAfterMs, this, [this, pid]() { reapRetired(pid); });
}

// ---------------------------------------------------------------- 模型维护

void DedicatedOllama::unloadFellBack() {
    // 改走用户 Ollama 时它加载过同一模型，让它卸载，免得两份同时占内存。要等那边全部答完：
    // 加载途中发的卸载请求不起作用，之后再到的句子又会让它继续常驻
    for (auto it = m_fellBack.begin(); it != m_fellBack.end();) {
        if (!it->answered || m_userInFlight.contains(it.key())) {
            ++it;
            continue;
        }
        const Key key = it.key();
        it = m_fellBack.erase(it);
        if (gaveUp(key)) continue;   // 以后一直由那边处理，卸了反而每次都要重新加载
        QNetworkReply* reply = post(key.first, "api/generate", { {"model", key.second}, {"keep_alive", 0} },
                                    m_options.probeTimeoutMs);
        connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    }
}

void DedicatedOllama::forgetModels() {
    ++m_epoch;
    m_cache.clear();
    m_foreignUrls.clear();
    m_failures.removeIf([](const auto& it) { return !it.key().second.isEmpty(); });   // 服务本身的问题不清
}

void DedicatedOllama::deleteModel(const QString& baseUrl, const QString& name) {
    QNetworkRequest req(QUrl(baseUrl + QStringLiteral("api/delete")));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setTransferTimeout(m_options.probeTimeoutMs);
    QNetworkReply* reply = m_manager->sendCustomRequest(
        req, "DELETE", QJsonDocument(QJsonObject{ {"model", name} }).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}

void DedicatedOllama::purgeOrphanVariants(const QString& customUrl) {
    const QString base = OpenAiProvider::ollamaBaseUrl(customUrl.trimmed().isEmpty() ? m_options.defaultUrl : customUrl);
    // 本平台不启用专用服务就不会有纯文字版，不必多发请求
    if (m_options.cliPath.isEmpty() || m_purging || !OpenAiProvider::isLocalOllamaUrl(base)) return;
    m_purging = true;

    QNetworkRequest req(QUrl(base + QStringLiteral("api/tags")));
    req.setTransferTimeout(m_options.probeTimeoutMs);
    QNetworkReply* tags = m_manager->get(req);
    connect(tags, &QNetworkReply::finished, this, [this, tags, base]() {
        tags->deleteLater();
        QStringList variants;
        QStringList others;
        // 不能用 parseOllamaTags：它会滤掉纯文字版
        for (const auto& value : jsonOf(tags).value("models").toArray()) {
            const QString name = value.toObject().value("name").toString();
            // 云端模型没有本地文件，查它可能要走外网、离线时会失败
            if (name.isEmpty() || !value.toObject().value("remote_host").toString().isEmpty()) continue;
            (isTextOnlyVariant(name) ? variants : others) << name;
        }
        if (variants.isEmpty()) {
            m_purging = false;
            return;
        }

        struct Survey {
            int pending = 0;
            bool failed = false;
            QSet<QString> prefixes;
        };
        auto survey = std::make_shared<Survey>();
        survey->pending = others.size();
        const auto finish = [this, survey, base, variants]() {
            m_purging = false;
            // 有一个查不到就可能误删仍在用的，整次放弃
            if (survey->failed) return;
            for (const QString& variant : variants) {
                if (survey->prefixes.contains(variant.section(QLatin1Char(':'), -1))) continue;
                LOG_INFO(QString("Removing orphaned text-only model %1").arg(variant));
                deleteModel(base, variant);
            }
        };
        if (others.isEmpty()) {
            finish();
            return;
        }
        for (const QString& name : std::as_const(others)) {
            QNetworkReply* shown = post(base, "api/show", { {"model", name} }, m_options.probeTimeoutMs);
            connect(shown, &QNetworkReply::finished, this, [shown, survey, finish]() {
                shown->deleteLater();
                if (shown->error() != QNetworkReply::NoError) {
                    survey->failed = true;
                } else {
                    const Modelfile file = parseModelfile(jsonOf(shown).value("modelfile").toString());
                    for (const QString& sha : file.shas) survey->prefixes.insert(sha.left(kShaPrefix));
                }
                if (--survey->pending == 0) finish();
            });
        }
    });
}
