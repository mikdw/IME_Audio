#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QProcess>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QTcpServer>
#include <QTemporaryDir>
#include <algorithm>
#include <functional>
#include <memory>

#ifdef Q_OS_UNIX
#include <csignal>
#endif

#include "services/TextPolishService.h"
#include "services/ollama/DedicatedOllama.h"
#include "services/textpolish/OpenAiProvider.h"
#include "utils/ProcessGroup.h"

namespace {

const QString kTranslator = QStringLiteral("hf.co/IndexTeam/Index-Translate-9B-GGUF:Q4_K_M");
const QString kMainSha = QString(64, QLatin1Char('a'));
const QString kProjectorSha = QString(64, QLatin1Char('b'));
const QString kVariant = QStringLiteral("imeaudio/text-only:") + QString(16, QLatin1Char('a'));

bool waitFor(const std::function<bool()>& cond, int ms = 8000) {
    QElapsedTimer t;
    t.start();
    while (!cond() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    return cond();
}

void pumpFor(int ms) {
    waitFor([]() { return false; }, ms);
}

int freePort() {
    QTcpServer server;   // 随机挑：几份测试并行时，系统分配的端口会撞上
    while (!server.listen(QHostAddress::LocalHost, quint16(QRandomGenerator::global()->bounded(49152, 65536)))) {}
    return server.serverPort();
}

bool gone(qint64 pid) { return processStartTime(pid) < 0; }

// 只结束这一个进程、不管它的子进程。Windows 没有 ::kill，那边整组测试都跳过，但仍要能编译
void killOnly(qint64 pid) {
#ifdef Q_OS_UNIX
    if (pid > 1) ::kill(static_cast<pid_t>(pid), SIGKILL);
#else
    Q_UNUSED(pid);
#endif
}

struct Result {
    int calls = 0;
    bool ok = false;
    QString text;
};

}

class DedicatedOllamaTest : public ::testing::Test {
protected:
    void SetUp() override {
#ifndef Q_OS_MACOS
        GTEST_SKIP() << "dedicated Ollama is macOS only";
#endif
        ASSERT_TRUE(m_dir.isValid());
        QDir().mkpath(modelsDir() + "/blobs");
        for (const QString& sha : { kMainSha, kProjectorSha }) write(modelsDir() + "/blobs/sha256-" + sha, "x");
        qputenv("FAKE_OLLAMA_LOG", logPath().toUtf8());
        qputenv("FAKE_OLLAMA_STORE", storePath().toUtf8());
        qputenv("FAKE_OLLAMA_CONTROL", controlPath().toUtf8());
        qunsetenv("OLLAMA_MODELS");
        qunsetenv("LLAMA_ARG_CACHE_RAM");
        m_userPort = freePort();
        setModel(kTranslator, translator());
    }

    void TearDown() override {
        m_dedicated.reset();
        if (m_user) {
            m_user->kill();
            m_user->waitForFinished();
        }
        // 断言失败时兜底：只清本测试的假程序所在的进程组
        for (const QJsonObject& e : entries("start")) {
            const qint64 pid = e.value("pid").toInteger();
            if (e.value("role") == "dedicated"
                && (processGroupRuns(pid, "fake_ollama") || processGroupRuns(pid, "llama-server")))
                signalProcessGroup(pid, true);
        }
        for (const char* name : { "FAKE_OLLAMA_LOG", "FAKE_OLLAMA_STORE", "FAKE_OLLAMA_CONTROL" }) qunsetenv(name);
    }

    QString modelsDir() const { return m_dir.path() + "/models"; }
    QString logPath() const { return m_dir.path() + "/fake.log"; }
    QString storePath() const { return m_dir.path() + "/store.json"; }
    QString controlPath() const { return m_dir.path() + "/control.json"; }
    QString statePath() const { return m_dir.path() + "/state.pid"; }
    QString userUrl() const { return QStringLiteral("http://127.0.0.1:%1").arg(m_userPort); }

    static void write(const QString& path, const QByteArray& data) {
        // 假程序随时可能在读：整份替换，不让它读到写了一半的内容
        QSaveFile f(path);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write(data);
        ASSERT_TRUE(f.commit());
    }
    static QByteArray read(const QString& path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }
    QJsonObject store() const { return QJsonDocument::fromJson(read(storePath())).object(); }
    void setModel(const QString& name, const QJsonValue& show) {
        QJsonObject s = store();
        if (show.isNull()) s.remove(name);
        else s.insert(name, show);
        write(storePath(), QJsonDocument(s).toJson());
    }
    void control(const QJsonObject& c) { write(controlPath(), QJsonDocument(c).toJson()); }

    QJsonObject translator(const QString& extraLines = {}) const {
        const QString blobs = modelsDir() + "/blobs/sha256-";
        return {
            {"modelfile", "# Modelfile\nFROM " + blobs + kMainSha + "\nFROM " + blobs + kProjectorSha
                              + "\nTEMPLATE \"\"\"{{ .Prompt }}\nPARAMETER \"inside the template\"\"\"\"\n" + extraLines},
            {"template", "{{ .Prompt }}"},
            {"model_info", QJsonObject{ {"general.architecture", "qwen3"} }},
            {"projector_info", QJsonObject{ {"clip.has_vision_encoder", true} }},
        };
    }

    // 不带看图部件的普通模型，用来润色
    QJsonObject plainModel() const {
        return { {"modelfile", "FROM " + modelsDir() + "/blobs/sha256-" + kProjectorSha + "\n"} };
    }

    QList<QJsonObject> entries(const QString& event) const {
        QList<QJsonObject> result;
        for (const QByteArray& line : read(logPath()).split('\n')) {
            const QJsonObject o = QJsonDocument::fromJson(line).object();
            if (o.value("event") == event) result << o;
        }
        return result;
    }
    QList<QJsonObject> starts() const {
        QList<QJsonObject> result;
        for (const QJsonObject& e : entries("start"))
            if (e.value("role") == "dedicated") result << e;
        return result;
    }
    QList<QJsonObject> requests(const QString& who, const QString& path) const {
        QList<QJsonObject> result;
        for (const QJsonObject& e : entries("request"))
            if (e.value("role") == who && e.value("path") == path) result << e.value("body").toObject();
        return result;
    }
    qint64 llamaPid() const {
        const auto list = entries("llama");
        return list.isEmpty() ? 0 : list.last().value("child").toInteger();
    }

    void startUser() {
        m_user = std::make_unique<QProcess>();
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("OLLAMA_HOST", QStringLiteral("127.0.0.1:%1").arg(m_userPort));
        m_user->setProcessEnvironment(env);
        const auto listening = [this]() {
            const auto all = entries("listening");
            return std::count_if(all.cbegin(), all.cend(), [](const QJsonObject& e) { return e.value("role") == "user"; });
        };
        const auto before = listening();
        m_user->start(IME_AUDIO_FAKE_OLLAMA, { "serve" });
        ASSERT_TRUE(waitFor([&]() { return listening() > before; }));
    }

    DedicatedOllama::Options options() const {
        DedicatedOllama::Options o;
        o.cliPath = IME_AUDIO_FAKE_OLLAMA;
        o.stateFile = statePath();
        o.defaultUrl = userUrl();   // 绝不能落到真的 11434 上
        o.killAfterMs = 1000;
        return o;
    }
    DedicatedOllama& dedicated() {
        if (!m_dedicated) m_dedicated = std::make_unique<DedicatedOllama>(options());
        return *m_dedicated;
    }

    DedicatedOllama::Endpoint resolve(const QString& url, const QString& model) {
        DedicatedOllama::Endpoint result;
        int calls = 0;
        dedicated().resolve(url, model, [&](const DedicatedOllama::Endpoint& e) {
            result = e;
            ++calls;
        });
        EXPECT_TRUE(waitFor([&]() { return calls > 0; }));
        EXPECT_EQ(calls, 1);
        return result;
    }
    DedicatedOllama::Endpoint resolve() { return resolve(userUrl(), kTranslator); }

    TextPolishService::RequestParams params(const QString& model) const {
        TextPolishService::RequestParams p;
        p.aiEngine = AiEngine::Ollama;
        p.customUrl = userUrl();
        p.model = model;
        p.targetLang = QStringLiteral("英文");
        p.translateOnly = true;
        return p;
    }
    std::shared_ptr<Result> startPolish(const QString& model = kTranslator) {
        if (!m_service) {
            m_service = std::make_unique<TextPolishService>(&m_nam);
            m_service->setDedicatedOllama(&dedicated());
        }
        auto result = std::make_shared<Result>();
        m_service->polishText(QStringLiteral("你好"), params(model), [result](bool ok, const QString& text, const QString&) {
            ++result->calls;
            result->ok = ok;
            result->text = text;
        });
        return result;
    }
    QString polish(const QString& model = kTranslator) {
        auto r = startPolish(model);
        EXPECT_TRUE(waitFor([&]() { return r->calls > 0; }));
        pumpFor(30);
        EXPECT_EQ(r->calls, 1);
        EXPECT_TRUE(r->ok);
        return r->text;
    }

    // 按自动识别语言模式的参数翻译一句菲律宾语，应由用户的 Ollama 译出
    void translateSpokenFilipino() {
        TextPolishService service(&m_nam);
        service.setDedicatedOllama(&dedicated());
        auto spoken = params(kTranslator);
        spoken.targetLang = QStringLiteral("简体中文");
        spoken.spokenLanguage = QStringLiteral("tl");
        auto result = std::make_shared<Result>();
        service.polishText(QStringLiteral("may tawad po ba"), spoken, [result](bool ok, const QString& text, const QString&) {
            ++result->calls;
            result->ok = ok;
            result->text = text;
        });
        ASSERT_TRUE(waitFor([&]() { return result->calls > 0; }));
        EXPECT_TRUE(result->ok);
        EXPECT_EQ(result->text, "user:" + kTranslator);
    }
    void expectSpokenFilipino(const QString& who) const {
        const auto chats = requests(who, "/api/chat");
        ASSERT_EQ(chats.size(), 1) << who.toStdString();
        const QJsonArray messages = chats.first().value("messages").toArray();
        ASSERT_EQ(messages.size(), 1) << who.toStdString();
        const QString content = messages.first().toObject().value("content").toString();
        EXPECT_TRUE(content.contains(QStringLiteral("菲律宾语口语"))) << who.toStdString() << ": " << content.toStdString();
        EXPECT_TRUE(content.contains(QStringLiteral("may tawad po ba"))) << who.toStdString();
    }

    // 一个"上次运行留下的"专用服务（带 llama-server）
    std::unique_ptr<QProcess> startLeftover(bool ignoreTerm = false) {
        control({ {"llama_child", true}, {"ignore_term", ignoreTerm} });
        auto p = std::make_unique<QProcess>();
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("OLLAMA_HOST", QStringLiteral("127.0.0.1:%1").arg(freePort()));
        env.insert("LLAMA_ARG_CACHE_RAM", "0");
        p->setProcessEnvironment(env);
        startAsGroupLeader(*p);
        p->start(IME_AUDIO_FAKE_OLLAMA, { "serve" });
        EXPECT_TRUE(waitFor([this]() { return llamaPid() > 0; }));
        return p;
    }

    QTemporaryDir m_dir;
    int m_userPort = 0;
    QNetworkAccessManager m_nam;
    std::unique_ptr<QProcess> m_user;
    std::unique_ptr<DedicatedOllama> m_dedicated;
    std::unique_ptr<TextPolishService> m_service;
};

TEST_F(DedicatedOllamaTest, StartsWithCacheOffAndServesTextOnlyVariant) {
    startUser();
    const auto ep = resolve();
    EXPECT_EQ(ep.generation, 1u);
    EXPECT_EQ(ep.servedModel, kVariant);
    EXPECT_GT(dedicated().processId(), 0);

    ASSERT_EQ(starts().size(), 1);
    const QJsonObject env = starts().first().value("env").toObject();
    EXPECT_EQ(env.value("OLLAMA_HOST").toString() + '/', ep.baseUrl.mid(7));
    EXPECT_EQ(env.value("LLAMA_ARG_CACHE_RAM").toString(), "0");
    EXPECT_EQ(env.value("OLLAMA_NOPRUNE").toString(), "1");
    EXPECT_EQ(env.value("OLLAMA_MODELS").toString(), modelsDir());
    EXPECT_TRUE(read(statePath()).startsWith(QByteArray::number(dedicated().processId()) + ' '));

    const auto created = requests("dedicated", "/api/create");
    ASSERT_EQ(created.size(), 1);
    EXPECT_EQ(created.first().value("model").toString(), kVariant);
    EXPECT_EQ(created.first().value("files").toObject().value("model.gguf").toString(), "sha256:" + kMainSha);
    EXPECT_EQ(created.first().value("stream").toBool(true), false);

    // 缓存命中：当场回调
    int calls = 0;
    dedicated().resolve(userUrl(), kTranslator, [&](const DedicatedOllama::Endpoint&) { ++calls; });
    EXPECT_EQ(calls, 1);
}

TEST_F(DedicatedOllamaTest, ExistingVariantIsReusedUntilModelsAreForgotten) {
    startUser();
    EXPECT_EQ(resolve().servedModel, kVariant);
    EXPECT_EQ(requests("user", "/api/show").size(), 1);
    dedicated().forgetModels();
    EXPECT_EQ(resolve().servedModel, kVariant);
    EXPECT_EQ(requests("user", "/api/show").size(), 2);
    EXPECT_EQ(requests("dedicated", "/api/create").size(), 1);
    EXPECT_EQ(starts().size(), 1);
}

TEST_F(DedicatedOllamaTest, MismatchedVariantIsRemoved) {
    startUser();
    control({ {"variant_template", "{{ .System }}"} });
    const auto ep = resolve();
    EXPECT_EQ(ep.servedModel, kTranslator);
    EXPECT_GT(ep.generation, 0u);
    EXPECT_TRUE(waitFor([this]() { return !store().contains(kVariant); }));
}

TEST_F(DedicatedOllamaTest, VariantWithExtraDirectivesIsNotUsed) {
    startUser();
    control({ {"variant_extra", "RENDERER custom\n"} });
    EXPECT_EQ(resolve().servedModel, kTranslator);
    EXPECT_TRUE(waitFor([this]() { return !store().contains(kVariant); }));
}

TEST_F(DedicatedOllamaTest, VariantSharedWithAnotherModelIsKept) {
    startUser();
    EXPECT_EQ(resolve().servedModel, kVariant);
    auto other = translator();
    other["template"] = "{{ .System }}{{ .Prompt }}";
    setModel("translate-other", other);
    EXPECT_EQ(resolve(userUrl(), "translate-other").servedModel, "translate-other");
    pumpFor(200);
    EXPECT_TRUE(store().contains(kVariant));
}

TEST_F(DedicatedOllamaTest, CreateFailureKeepsOriginalName) {
    startUser();
    control({ {"create_fail", true} });
    const auto ep = resolve();
    EXPECT_EQ(ep.servedModel, kTranslator);
    EXPECT_GT(ep.generation, 0u);
}

TEST_F(DedicatedOllamaTest, OnlyCleanTranslationModelsAreSplit) {
    startUser();
    setModel("gemma3:4b", translator());
    setModel("translate-params", [this]() { auto m = translator(); m["parameters"] = "temperature 1"; return m; }());
    setModel("translate-system", [this]() { auto m = translator(); m["system"] = "hi"; return m; }());
    setModel("translate-text", [this]() { auto m = translator(); m.remove("projector_info"); return m; }());
    setModel("translate-extra", translator("RENDERER custom\n"));   // 紧跟在以引号结尾的模板后面
    for (const QString& name : { "gemma3:4b", "translate-params", "translate-system", "translate-text", "translate-extra" })
        EXPECT_EQ(resolve(userUrl(), name).servedModel, name) << name.toStdString();
    EXPECT_TRUE(requests("dedicated", "/api/create").isEmpty());
}

TEST_F(DedicatedOllamaTest, UserEndpointWhenServiceCannotHelp) {
    startUser();
    int calls = 0;
    dedicated().resolve("http://192.0.2.1:11434", kTranslator, [&](const DedicatedOllama::Endpoint& e) {
        ++calls;
        EXPECT_EQ(e.generation, 0u);
        EXPECT_EQ(e.baseUrl, "http://192.0.2.1:11434");
    });
    EXPECT_EQ(calls, 1);   // 远程地址当场回调，不去探测
    EXPECT_EQ(resolve(userUrl(), "translate-missing").generation, 0u);

    auto elsewhere = translator();
    elsewhere["modelfile"] = "FROM /root/.ollama/models/blobs/sha256-" + kMainSha + "\n";
    setModel("translate-docker", elsewhere);
    EXPECT_EQ(resolve(userUrl(), "translate-docker").generation, 0u);
    // 结论按地址记住
    const int shows = requests("user", "/api/show").size();
    EXPECT_EQ(resolve().generation, 0u);
    EXPECT_EQ(requests("user", "/api/show").size(), shows);
    EXPECT_TRUE(starts().isEmpty());
}

TEST_F(DedicatedOllamaTest, CloudModelIsLookedUpOnce) {
    startUser();
    setModel("translate-cloud", QJsonObject{ {"modelfile", "FROM translate-cloud\n"} });
    for (int i = 0; i < 3; ++i) {
        const auto ep = resolve(userUrl(), "translate-cloud");
        EXPECT_EQ(ep.generation, 0u);
        EXPECT_EQ(ep.servedModel, "translate-cloud");
    }
    EXPECT_EQ(requests("user", "/api/show").size(), 1);
    EXPECT_TRUE(starts().isEmpty());
}

TEST_F(DedicatedOllamaTest, UserDownOnDefaultAddressStillStarts) {
    // 专用服务从清单里读得到模型，用户的 Ollama 没开
    const auto ep = resolve(QString(), kTranslator);
    EXPECT_EQ(ep.servedModel, kVariant);
    ASSERT_EQ(starts().size(), 1);
    EXPECT_FALSE(starts().first().value("env").toObject().contains("OLLAMA_MODELS"));
}

// 默认端口可能转发到别的机器：只是没回应，不能擅自换成本机的模型
TEST_F(DedicatedOllamaTest, SilentDefaultAddressIsNotTakenAsDown) {
    QTcpServer silent;
    ASSERT_TRUE(silent.listen(QHostAddress::LocalHost, m_userPort));
    auto o = options();
    o.probeTimeoutMs = 200;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    for (int i = 0; i < 3; ++i) EXPECT_EQ(resolve().generation, 0u);
    EXPECT_TRUE(starts().isEmpty());
    // 总不回应就不再问，免得每句都白等
    int calls = 0;
    dedicated().resolve(userUrl(), kTranslator, [&](const DedicatedOllama::Endpoint&) { ++calls; });
    EXPECT_EQ(calls, 1);
}

TEST_F(DedicatedOllamaTest, UserDownOnOtherAddressStaysThere) {
    const QString other = QStringLiteral("http://127.0.0.1:%1").arg(freePort());
    EXPECT_EQ(resolve(other, kTranslator).generation, 0u);
    EXPECT_TRUE(starts().isEmpty());
}

TEST_F(DedicatedOllamaTest, ThreeStartFailuresDisableIt) {
    startUser();
    control({ {"exit_on_start", true} });
    for (int i = 0; i < 3; ++i) EXPECT_EQ(polish(), "user:" + kTranslator);
    EXPECT_EQ(starts().size(), 3);
    control({});
    EXPECT_EQ(polish(), "user:" + kTranslator);
    EXPECT_EQ(starts().size(), 3);
}

TEST_F(DedicatedOllamaTest, StartTimeoutLeavesNothingRunning) {
    startUser();
    control({ {"never_ready", true}, {"llama_child", true} });
    auto o = options();
    o.startTimeoutMs = 1000;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    EXPECT_EQ(resolve().generation, 0u);
    EXPECT_EQ(dedicated().processId(), 0);
    ASSERT_EQ(starts().size(), 1);
    const qint64 serve = starts().first().value("pid").toInteger();
    ASSERT_GT(llamaPid(), 0);
    EXPECT_TRUE(waitFor([&]() { return gone(serve) && gone(llamaPid()); }));
}

TEST_F(DedicatedOllamaTest, MissingProgramFallsBack) {
    startUser();
    auto o = options();
    o.cliPath = m_dir.path() + "/no-such-ollama";
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    EXPECT_EQ(polish(), "user:" + kTranslator);
}

TEST_F(DedicatedOllamaTest, ChatFailureRetriesOnUserThenUnloadsThere) {
    startUser();
    control({ {"chat_status", 500} });
    EXPECT_EQ(polish(), "user:" + kTranslator);
    EXPECT_EQ(dedicated().processId(), 0);
    EXPECT_TRUE(requests("user", "/api/generate").isEmpty());

    control({});
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
    ASSERT_TRUE(waitFor([this]() { return !requests("user", "/api/generate").isEmpty(); }));
    const auto unload = requests("user", "/api/generate");
    ASSERT_EQ(unload.size(), 1);
    EXPECT_EQ(unload.first().value("model").toString(), kTranslator);
    EXPECT_EQ(unload.first().value("keep_alive").toInt(-1), 0);
}

TEST_F(DedicatedOllamaTest, SuccessResetsTheFailureCount) {
    startUser();
    for (const QString& failure : { "chat_status", "exit_on_start", "chat_status", "exit_on_start", "chat_status" }) {
        killOnly(dedicated().processId());
        waitFor([this]() { return dedicated().processId() == 0; });
        control({ {failure, failure == "chat_status" ? QJsonValue(500) : QJsonValue(true)} });
        polish();
        control({});
        EXPECT_EQ(polish(), "dedicated:" + kVariant) << failure.toStdString();
    }
}

TEST_F(DedicatedOllamaTest, ServiceThatNeverDescribesModelsIsGivenUp) {
    startUser();
    control({ {"show_delay_ms", 20000} });
    auto o = options();
    o.startTimeoutMs = 600;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    for (int i = 0; i < 4; ++i) EXPECT_EQ(polish(), "user:" + kTranslator);
    EXPECT_EQ(starts().size(), 3);
}

// 中途换掉的服务不理会 SIGTERM：不能一直占着内存
TEST_F(DedicatedOllamaTest, StubbornServiceIsKilledWhileRunning) {
    startUser();
    control({ {"llama_child", true}, {"ignore_term", true}, {"chat_status", 500} });
    EXPECT_EQ(polish(), "user:" + kTranslator);
    const qint64 serve = starts().first().value("pid").toInteger();
    EXPECT_FALSE(gone(serve));   // 先礼后兵：没有上来就强杀
    EXPECT_TRUE(waitFor([&]() { return gone(serve) && gone(llamaPid()); }));
}

// 改走用户 Ollama 的那句还没完，这时重新起服务会让两份大模型同时占内存：后面的句子先跟着走那边
TEST_F(DedicatedOllamaTest, StaysOnUserUntilTheFallbackIsAnswered) {
    startUser();
    control({ {"chat_status", 500}, {"user_chat_delay_ms", 400} });
    auto first = startPolish();
    ASSERT_TRUE(waitFor([this]() { return requests("user", "/api/chat").size() == 1; }));
    control({ {"user_chat_delay_ms", 400} });
    auto second = startPolish();
    ASSERT_TRUE(waitFor([&]() { return first->calls && second->calls; }));
    EXPECT_EQ(second->text, "user:" + kTranslator);
    EXPECT_EQ(starts().size(), 1);

    EXPECT_EQ(polish(), "dedicated:" + kVariant);
    EXPECT_TRUE(waitFor([this]() { return requests("user", "/api/generate").size() == 1; }));
}

// 真 Ollama 在模型加载途中不理会卸载请求：专用服务还在跑时也要等那边答完再发
TEST_F(DedicatedOllamaTest, UnloadWaitsUntilTheUserSideIsIdle) {
    startUser();
    control({ {"chat_status", 400}, {"user_chat_delay_ms", 500} });
    auto rejected = startPolish();
    ASSERT_TRUE(waitFor([this]() { return requests("user", "/api/chat").size() == 1; }));
    control({ {"user_chat_delay_ms", 500} });
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
    ASSERT_EQ(rejected->calls, 0);
    EXPECT_TRUE(requests("user", "/api/generate").isEmpty());
    ASSERT_TRUE(waitFor([&]() { return rejected->calls > 0; }));
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
    EXPECT_TRUE(waitFor([this]() { return requests("user", "/api/generate").size() == 1; }));
}

// 句子一直接得上：用户那边始终有没答完的，也要能回到专用服务，否则内存又会一直涨
TEST_F(DedicatedOllamaTest, ReturnsToTheServiceEvenWhenSentencesKeepOverlapping) {
    startUser();
    control({ {"chat_status", 500}, {"user_chat_delay_ms", 300} });
    QList<std::shared_ptr<Result>> all{ startPolish() };
    ASSERT_TRUE(waitFor([this]() { return requests("user", "/api/chat").size() == 1; }));
    control({ {"user_chat_delay_ms", 300} });
    const auto back = [&]() {
        return std::any_of(all.cbegin(), all.cend(), [](const auto& r) { return r->text.startsWith("dedicated:"); });
    };
    for (int i = 0; i < 60 && !back(); ++i) {
        all << startPolish();
        pumpFor(60);
    }
    EXPECT_TRUE(back());
    EXPECT_TRUE(waitFor([&]() { return std::all_of(all.cbegin(), all.cend(), [](const auto& r) { return r->calls == 1 && r->ok; }); }));
    EXPECT_EQ(starts().size(), 2);
}

TEST_F(DedicatedOllamaTest, DoesNotWaitForeverForTheUserSide) {
    startUser();
    control({ {"chat_status", 500}, {"user_chat_delay_ms", 20000} });
    auto o = options();
    o.fallbackWaitMs = 300;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    auto stuck = startPolish();
    ASSERT_TRUE(waitFor([this]() { return requests("user", "/api/chat").size() == 1; }));
    control({});
    pumpFor(350);
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
    EXPECT_EQ(stuck->calls, 0);
}

// 积压时排在后面的句子等得久，但服务一直在答，不能当成挂住
TEST_F(DedicatedOllamaTest, BusyServiceIsNotTakenAsHung) {
    startUser();
    control({ {"chat_serial", true}, {"chat_delay_ms", 250} });
    auto o = options();
    o.silenceTimeoutMs = 700;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    QList<std::shared_ptr<Result>> all;
    for (int i = 0; i < 6; ++i) all << startPolish();
    ASSERT_TRUE(waitFor([&]() { return std::all_of(all.cbegin(), all.cend(), [](const auto& r) { return r->calls > 0; }); }));
    for (const auto& r : all) EXPECT_EQ(r->text, "dedicated:" + kVariant);
    EXPECT_EQ(starts().size(), 1);
    // 都答完之后闲着也不算挂住
    pumpFor(800);
    EXPECT_GT(dedicated().processId(), 0);
}

// Qt 对同一地址最多 6 条连接：句子积压时，查询不能和它们排在一起，否则会被当成没有回应
TEST_F(DedicatedOllamaTest, BacklogOnTheUserSideDoesNotDisableTheService) {
    startUser();
    control({ {"chat_delay_ms", 20000}, {"user_chat_delay_ms", 1200} });
    auto o = options();
    o.probeTimeoutMs = 250;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    QList<std::shared_ptr<Result>> all;
    for (int i = 0; i < 8; ++i) all << startPolish();
    ASSERT_TRUE(waitFor([this]() { return !requests("dedicated", "/api/chat").isEmpty(); }));
    killOnly(dedicated().processId());
    ASSERT_TRUE(waitFor([this]() { return !requests("user", "/api/chat").isEmpty(); }));
    for (int i = 0; i < 3; ++i) EXPECT_EQ(resolve().generation, 0u);
    ASSERT_TRUE(waitFor([&]() { return std::all_of(all.cbegin(), all.cend(), [](const auto& r) { return r->calls > 0; }); }));
    control({});
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
}

TEST_F(DedicatedOllamaTest, BacklogOnTheServiceDoesNotStopIt) {
    startUser();
    setModel("gemma3:4b", translator());
    control({ {"chat_delay_ms", 1500} });
    auto o = options();
    o.startTimeoutMs = 800;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    QList<std::shared_ptr<Result>> all;
    for (int i = 0; i < 8; ++i) all << startPolish();
    ASSERT_TRUE(waitFor([this]() { return requests("dedicated", "/api/chat").size() >= 6; }));
    EXPECT_EQ(resolve(userUrl(), "gemma3:4b").generation, 1u);
}

// 排在后面、还没发到用户 Ollama 的句子会让模型继续常驻：全部答完才卸载，而且不必等下一句
TEST_F(DedicatedOllamaTest, UnloadComesAfterTheWholeBacklog) {
    startUser();
    control({ {"chat_delay_ms", 20000}, {"user_chat_delay_ms", 400}, {"user_chat_serial", true} });
    QList<std::shared_ptr<Result>> all;
    for (int i = 0; i < 8; ++i) all << startPolish();
    ASSERT_TRUE(waitFor([this]() { return !requests("dedicated", "/api/chat").isEmpty(); }));
    killOnly(dedicated().processId());
    ASSERT_TRUE(waitFor([&]() { return std::any_of(all.cbegin(), all.cend(), [](const auto& r) { return r->calls > 0; }); }));
    control({ {"user_chat_delay_ms", 400}, {"user_chat_serial", true} });
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
    EXPECT_TRUE(requests("user", "/api/generate").isEmpty());
    ASSERT_TRUE(waitFor([this]() { return !requests("user", "/api/generate").isEmpty(); }));
    for (const auto& r : all) EXPECT_EQ(r->calls, 1);
}

TEST_F(DedicatedOllamaTest, OneBatchOfRejectionsDoesNotGiveUpTheModel) {
    startUser();
    control({ {"chat_status", 400} });
    QList<std::shared_ptr<Result>> all;
    for (int i = 0; i < 4; ++i) all << startPolish();
    ASSERT_TRUE(waitFor([&]() { return std::all_of(all.cbegin(), all.cend(), [](const auto& r) { return r->calls > 0; }); }));
    control({});
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
}

TEST_F(DedicatedOllamaTest, ServiceThatNeverAnswersIsReplaced) {
    startUser();
    control({ {"chat_delay_ms", 20000} });
    auto o = options();
    o.silenceTimeoutMs = 300;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    auto first = startPolish();
    auto second = startPolish();
    ASSERT_TRUE(waitFor([&]() { return first->calls && second->calls; }));
    EXPECT_EQ(first->text, "user:" + kTranslator);
    EXPECT_EQ(second->text, "user:" + kTranslator);
    EXPECT_EQ(dedicated().processId(), 0);
    // 重新起的那个也挂住：照样要能发现
    EXPECT_EQ(polish(), "user:" + kTranslator);
    EXPECT_EQ(starts().size(), 2);
}

// 一个模型挂住、另一个照常回答：不能被后者的回答掩盖，否则挂住的句子会等到上层总时限，丢掉译文
TEST_F(DedicatedOllamaTest, HungModelIsNoticedWhileAnotherKeepsAnswering) {
    startUser();
    setModel("gemma3:4b", plainModel());
    control({ {"chat_delay_model", kVariant}, {"chat_delay_ms", 20000} });
    auto o = options();
    o.silenceTimeoutMs = 600;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    EXPECT_EQ(polish("gemma3:4b"), "dedicated:gemma3:4b");
    // 一直挂住就只放弃它一个，不能因为另一个总成功而每隔一会儿重启一次
    for (int round = 0; round < 4; ++round) {
        auto hung = startPolish();
        QElapsedTimer waited;
        waited.start();
        while (!hung->calls && waited.elapsed() < 3000) {
            EXPECT_TRUE(polish("gemma3:4b").endsWith(":gemma3:4b"));
            pumpFor(60);
        }
        EXPECT_EQ(hung->text, "user:" + kTranslator) << round;
        EXPECT_LT(waited.elapsed(), 2000) << round;
    }
    EXPECT_EQ(polish("gemma3:4b"), "dedicated:gemma3:4b");
    EXPECT_EQ(starts().size(), 4);
}

// 两个模型的请求叠在一起时，按先到期的那个算
TEST_F(DedicatedOllamaTest, EarliestSilenceIsNoticedFirst) {
    startUser();
    setModel("gemma3:4b", plainModel());
    auto o = options();
    o.silenceTimeoutMs = 1000;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    ASSERT_GT(resolve().generation, 0u);
    ASSERT_GT(resolve(userUrl(), "gemma3:4b").generation, 0u);
    control({ {"chat_delay_ms", 20000} });
    QElapsedTimer waited;
    waited.start();
    auto first = startPolish();
    pumpFor(800);
    auto second = startPolish("gemma3:4b");
    ASSERT_TRUE(waitFor([&]() { return first->calls > 0; }));
    EXPECT_LT(waited.elapsed(), 1500);
    EXPECT_EQ(first->text, "user:" + kTranslator);
}

// 同一地址最多 6 条连接：另一个模型的句子还排在积压后面没发出去，不能算它挂住
TEST_F(DedicatedOllamaTest, WaitingBehindABacklogIsNotTakenAsHung) {
    startUser();
    setModel("gemma3:4b", plainModel());
    auto o = options();
    o.silenceTimeoutMs = 1000;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    ASSERT_GT(resolve().generation, 0u);
    ASSERT_GT(resolve(userUrl(), "gemma3:4b").generation, 0u);
    control({ {"chat_serial", true}, {"chat_delay_ms", 110} });
    QList<std::shared_ptr<Result>> all;
    for (int i = 0; i < 18; ++i) all << startPolish();
    all << startPolish("gemma3:4b");
    ASSERT_TRUE(waitFor([&]() { return std::all_of(all.cbegin(), all.cend(), [](const auto& r) { return r->calls > 0; }); }));
    for (const auto& r : all) EXPECT_TRUE(r->text.startsWith("dedicated:"));
    EXPECT_EQ(starts().size(), 1);
}

// 去掉 think 字段重发一次的只算一句：多算的话，闲下来以后会被当成还有一句没答
TEST_F(DedicatedOllamaTest, RetryWithoutThinkIsCountedOnce) {
    startUser();
    control({ {"chat_no_think", true} });
    auto o = options();
    o.silenceTimeoutMs = 400;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
    EXPECT_EQ(requests("dedicated", "/api/chat").size(), 2);
    pumpFor(600);
    EXPECT_GT(dedicated().processId(), 0);
}

// 换掉服务之后才到的"已发出"：算到新服务头上的话，永远等不到它答完
TEST_F(DedicatedOllamaTest, SentSignalOfAReplacedServiceIsIgnored) {
    startUser();
    auto o = options();
    o.silenceTimeoutMs = 300;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    const auto old = resolve();
    dedicated().stop();
    const auto current = resolve();
    ASSERT_GT(current.generation, old.generation);
    dedicated().requestSent(old);
    pumpFor(500);
    EXPECT_GT(dedicated().processId(), 0);
}

// 挂住的模型占满了连接，后面的句子没发出去：改走用户的 Ollama，但不能连它的模型一起放弃
TEST_F(DedicatedOllamaTest, ModelStuckBehindAHungOneIsNotGivenUp) {
    startUser();
    setModel("gemma3:4b", plainModel());
    control({ {"chat_delay_model", kVariant}, {"chat_delay_ms", 20000} });
    auto o = options();
    o.silenceTimeoutMs = 600;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    for (int round = 0; round < 3; ++round) {
        QList<std::shared_ptr<Result>> all;
        ASSERT_GT(resolve().generation, 0u);
        ASSERT_GT(resolve(userUrl(), "gemma3:4b").generation, 0u);
        for (int i = 0; i < 7; ++i) all << startPolish();
        all << startPolish("gemma3:4b");
        ASSERT_TRUE(waitFor([&]() { return std::all_of(all.cbegin(), all.cend(), [](const auto& r) { return r->calls > 0; }); }));
        for (const auto& r : all) EXPECT_TRUE(r->text.startsWith("user:"));
    }
    EXPECT_EQ(resolve().generation, 0u);
    EXPECT_EQ(polish("gemma3:4b"), "dedicated:gemma3:4b");
}

// 某个模型的查询总是没有回应，另一个照常：只放弃它，不能反复重启
TEST_F(DedicatedOllamaTest, ModelWhoseLookupHangsIsGivenUpAlone) {
    startUser();
    setModel("gemma3:4b", plainModel());
    control({ {"show_delay_model", kTranslator}, {"show_delay_ms", 20000}, {"user_show_delay_ms", 0} });
    auto o = options();
    o.startTimeoutMs = 600;
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(polish(), "user:" + kTranslator);
        EXPECT_EQ(polish("gemma3:4b"), "dedicated:gemma3:4b");
    }
    EXPECT_EQ(starts().size(), 4);
}

// 专用服务上总是查不了某个模型：每句都改走再卸载，用户那边就得每句重新加载一次
TEST_F(DedicatedOllamaTest, ModelTheServiceCannotDescribeIsGivenUp) {
    startUser();
    setModel("gemma3:4b", plainModel());
    control({ {"show_fail", kTranslator} });
    for (int i = 0; i < 6; ++i) EXPECT_EQ(polish(), "user:" + kTranslator);
    pumpFor(100);
    EXPECT_LE(requests("user", "/api/generate").size(), 2);
    EXPECT_EQ(polish("gemma3:4b"), "dedicated:gemma3:4b");
    EXPECT_EQ(starts().size(), 1);
    // 重新下载过就再给一次机会
    control({});
    EXPECT_EQ(polish(), "user:" + kTranslator);
    dedicated().forgetModels();
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
}

// 用户的 Ollama 没开时，只能按默认目录猜：找不到模型不能怪服务
TEST_F(DedicatedOllamaTest, MissingModelIsNotCountedWhileTheUserSideIsDown) {
    setModel(kTranslator, QJsonValue::Null);
    for (int i = 0; i < 4; ++i) {
        auto r = startPolish();
        ASSERT_TRUE(waitFor([&]() { return r->calls > 0; }));
        EXPECT_FALSE(r->ok);
    }
    setModel(kTranslator, translator());
    startUser();
    EXPECT_EQ(polish(), "dedicated:" + kVariant);

    // 服务是在用户的 Ollama 开着时起的，之后那边才关掉：也一样
    m_user->kill();
    m_user->waitForFinished();
    for (int i = 0; i < 4; ++i) {
        auto r = startPolish("gemma3:4b");
        ASSERT_TRUE(waitFor([&]() { return r->calls > 0; }));
        EXPECT_FALSE(r->ok);
    }
    setModel("gemma3:4b", plainModel());
    startUser();
    EXPECT_EQ(polish("gemma3:4b"), "dedicated:gemma3:4b");
}

TEST_F(DedicatedOllamaTest, ModelThatIsAlwaysRejectedIsGivenUpWhileAnotherIsBusy) {
    startUser();
    setModel("gemma3:4b", plainModel());
    EXPECT_EQ(polish("gemma3:4b"), "dedicated:gemma3:4b");
    control({ {"chat_reject_model", kVariant}, {"chat_delay_model", "gemma3:4b"}, {"chat_delay_ms", 20000} });
    auto busy = startPolish("gemma3:4b");
    for (int i = 0; i < 6; ++i) EXPECT_EQ(polish(), "user:" + kTranslator);
    pumpFor(100);
    EXPECT_LE(requests("user", "/api/generate").size(), 2);
    EXPECT_EQ(starts().size(), 1);
    EXPECT_EQ(busy->calls, 0);
}

// 共用同一份纯文字版的另一个模型没改走过：用户可能正在别处用它，不能让那边卸载
TEST_F(DedicatedOllamaTest, OnlyModelsThatFellBackAreUnloaded) {
    startUser();
    setModel("translate-twin", translator());
    EXPECT_EQ(resolve(userUrl(), "translate-twin").servedModel, kVariant);
    control({ {"chat_status", 400} });
    EXPECT_EQ(polish(), "user:" + kTranslator);
    control({});
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
    pumpFor(100);
    const auto unloads = requests("user", "/api/generate");
    ASSERT_EQ(unloads.size(), 1);
    EXPECT_EQ(unloads.first().value("model").toString(), kTranslator);
}

TEST_F(DedicatedOllamaTest, RejectedRequestDoesNotStopTheService) {
    startUser();
    control({ {"chat_status", 400} });
    EXPECT_EQ(polish(), "user:" + kTranslator);
    EXPECT_GT(dedicated().processId(), 0);
    control({});
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
    EXPECT_EQ(starts().size(), 1);
}

// 纯文字版被用户自己删了：换原模型重新解析，而不是一直拿着失效的名字
TEST_F(DedicatedOllamaTest, DeletedVariantIsCreatedAgain) {
    startUser();
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
    setModel(kVariant, QJsonValue::Null);
    control({ {"chat_status", 404} });
    EXPECT_EQ(polish(), "user:" + kTranslator);
    control({});
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
    EXPECT_EQ(requests("dedicated", "/api/create").size(), 2);
}

TEST_F(DedicatedOllamaTest, ModelThatAlwaysFailsIsGivenUpAlone) {
    startUser();
    setModel("gemma3:4b", QJsonObject{ {"modelfile", "FROM " + modelsDir() + "/blobs/sha256-" + kProjectorSha + "\n"} });
    control({ {"chat_fail_model", kVariant} });
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(polish(), "user:" + kTranslator);
        EXPECT_EQ(polish("gemma3:4b"), "dedicated:gemma3:4b");
    }
    EXPECT_EQ(starts().size(), 4);   // 失败 3 次各重启一次，之后只有它改走用户的 Ollama
    pumpFor(100);
    EXPECT_EQ(requests("user", "/api/generate").size(), 2);   // 放弃之后不再让那边卸载它
}

TEST_F(DedicatedOllamaTest, NothingStartsAfterGivingUpDuringALookup) {
    startUser();
    setModel("gemma3:4b", translator());
    control({ {"exit_on_start", true} });
    polish();
    polish();
    control({});
    ASSERT_GT(resolve().generation, 0u);
    control({ {"user_show_delay_ms", 500} });
    DedicatedOllama::Endpoint late;
    int calls = 0;
    dedicated().resolve(userUrl(), "gemma3:4b", [&](const DedicatedOllama::Endpoint& e) { late = e; ++calls; });
    ASSERT_TRUE(waitFor([this]() { return requests("user", "/api/show").last().value("model") == "gemma3:4b"; }));
    killOnly(dedicated().processId());
    ASSERT_TRUE(waitFor([&]() { return calls > 0; }));
    EXPECT_EQ(late.generation, 0u);
    EXPECT_EQ(starts().size(), 3);
}

TEST_F(DedicatedOllamaTest, KilledMidRequestIsRetriedAndCleanedUp) {
    startUser();
    control({ {"llama_child", true}, {"chat_delay_ms", 20000} });
    auto first = startPolish();
    auto second = startPolish();
    ASSERT_TRUE(waitFor([this]() { return requests("dedicated", "/api/chat").size() == 2; }));
    const qint64 llama = llamaPid();
    ASSERT_GT(llama, 0);
    killOnly(dedicated().processId());
    ASSERT_TRUE(waitFor([&]() { return first->calls && second->calls; }));
    pumpFor(50);
    EXPECT_EQ(first->calls, 1);
    EXPECT_EQ(second->calls, 1);
    EXPECT_EQ(first->text, "user:" + kTranslator);
    EXPECT_EQ(second->text, "user:" + kTranslator);
    // 进程一死就给整组补信号，不能拖到强杀才清掉
    EXPECT_TRUE(waitFor([&]() { return gone(llama); }, 700));

    // 一次死亡只算一次失败：还能再起
    control({});
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
}

TEST_F(DedicatedOllamaTest, ConcurrentResolvesShareOneStartInOrder) {
    startUser();
    QList<int> order;
    for (int i = 0; i < 3; ++i) {
        dedicated().resolve(userUrl(), kTranslator, [&order, i](const DedicatedOllama::Endpoint& e) {
            EXPECT_EQ(e.generation, 1u);
            order << i;
        });
    }
    ASSERT_TRUE(waitFor([&]() { return order.size() == 3; }));
    EXPECT_EQ(order, (QList<int>{ 0, 1, 2 }));
    EXPECT_EQ(starts().size(), 1);
}

TEST_F(DedicatedOllamaTest, ConcurrentResolvesShareOneFailedStart) {
    startUser();
    control({ {"exit_on_start", true} });
    QList<int> order;
    for (int i = 0; i < 3; ++i) {
        dedicated().resolve(userUrl(), kTranslator, [&order, i](const DedicatedOllama::Endpoint& e) {
            EXPECT_EQ(e.generation, 0u);
            order << i;
        });
    }
    ASSERT_TRUE(waitFor([&]() { return order.size() == 3; }));
    pumpFor(200);
    EXPECT_EQ(order, (QList<int>{ 0, 1, 2 }));
    EXPECT_EQ(starts().size(), 1);
}

TEST_F(DedicatedOllamaTest, DifferentModelsQueuedTogetherAreAllAnswered) {
    startUser();
    setModel("gemma3:4b", translator());
    int calls = 0;
    for (const QString& model : { kTranslator, QStringLiteral("gemma3:4b") }) {
        dedicated().resolve(userUrl(), model, [&](const DedicatedOllama::Endpoint& e) {
            EXPECT_EQ(e.generation, 1u);
            ++calls;
        });
    }
    EXPECT_TRUE(waitFor([&]() { return calls == 2; }));
}

TEST_F(DedicatedOllamaTest, RestartsWhenTheModelsDirectoryChanges) {
    startUser();
    ASSERT_GT(resolve().generation, 0u);
    const QString other = m_dir.path() + "/models2";
    QDir().mkpath(other + "/blobs");
    write(other + "/blobs/sha256-" + kMainSha, "x");
    setModel("gemma3:4b", QJsonObject{ {"modelfile", "FROM " + other + "/blobs/sha256-" + kMainSha + "\n"} });
    EXPECT_EQ(resolve(userUrl(), "gemma3:4b").generation, 2u);
    ASSERT_EQ(starts().size(), 2);
    EXPECT_EQ(starts().last().value("env").toObject().value("OLLAMA_MODELS").toString(), other);
    EXPECT_TRUE(waitFor([this]() { return gone(starts().first().value("pid").toInteger()); }));
}

// 解析途中模型被重新下载：这次的结果不能记住
TEST_F(DedicatedOllamaTest, ForgettingDuringALookupDropsItsResult) {
    startUser();
    control({ {"user_show_delay_ms", 300} });
    int calls = 0;
    dedicated().resolve(userUrl(), kTranslator, [&](const DedicatedOllama::Endpoint&) { ++calls; });
    ASSERT_TRUE(waitFor([this]() { return requests("user", "/api/show").size() == 1; }));
    dedicated().forgetModels();
    ASSERT_TRUE(waitFor([&]() { return calls == 1; }));
    resolve();
    EXPECT_EQ(requests("user", "/api/show").size(), 2);
}

// Windows、Linux 和没装 Ollama 时：一个多余的请求都不发。装好之后补上路径就启用
TEST_F(DedicatedOllamaTest, WithoutAProgramNothingChangesUntilOneIsInstalled) {
    startUser();
    auto o = options();
    o.cliPath.clear();
    m_dedicated = std::make_unique<DedicatedOllama>(o);
    EXPECT_EQ(polish(), "user:" + kTranslator);
    dedicated().purgeOrphanVariants(userUrl());
    pumpFor(150);
    EXPECT_TRUE(requests("user", "/api/show").isEmpty());
    EXPECT_TRUE(requests("user", "/api/tags").isEmpty());

    dedicated().setCliPath(IME_AUDIO_FAKE_OLLAMA);
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
}

// LM Studio 之类也常填本机地址，不能被带到专用服务上
TEST_F(DedicatedOllamaTest, OtherEnginesAreNotRedirected) {
    startUser();
    auto p = params(kTranslator);
    p.aiEngine = AiEngine::OpenAi;
    m_service = std::make_unique<TextPolishService>(&m_nam);
    m_service->setDedicatedOllama(&dedicated());
    int calls = 0;
    m_service->polishText("hi", p, [&](bool, const QString&, const QString&) { ++calls; });
    EXPECT_TRUE(waitFor([&]() { return calls > 0; }));
    EXPECT_TRUE(requests("user", "/api/show").isEmpty());
    EXPECT_TRUE(starts().isEmpty());
}

TEST_F(DedicatedOllamaTest, StopAnswersPendingRequests) {
    startUser();
    control({ {"never_ready", true} });
    int calls = 0;
    for (int i = 0; i < 2; ++i) {
        dedicated().resolve(userUrl(), kTranslator, [&](const DedicatedOllama::Endpoint& e) {
            EXPECT_EQ(e.generation, 0u);
            ++calls;
        });
    }
    ASSERT_TRUE(waitFor([this]() { return !starts().isEmpty(); }));
    dedicated().stop();
    EXPECT_EQ(calls, 2);
    EXPECT_TRUE(gone(starts().first().value("pid").toInteger()));
}

TEST_F(DedicatedOllamaTest, StopAndDestructorLeaveNoProcess) {
    startUser();
    control({ {"llama_child", true} });
    for (const bool destroy : { false, true }) {
        ASSERT_GT(resolve().generation, 0u);
        const qint64 serve = dedicated().processId();
        const qint64 llama = llamaPid();
        ASSERT_FALSE(gone(llama));
        QElapsedTimer spent;
        spent.start();
        if (destroy) m_dedicated.reset();
        else dedicated().stop();
        EXPECT_LT(spent.elapsed(), 900);   // 听话的服务不该等到强杀那一步
        EXPECT_TRUE(gone(serve));
        EXPECT_TRUE(waitFor([&]() { return gone(llama); }, 1000));
        EXPECT_FALSE(QFile::exists(statePath()));
    }
}

// 翻译途中退出软件：不再回调，也不留进程
TEST_F(DedicatedOllamaTest, DestructorDropsRequestsInFlight) {
    startUser();
    setModel("gemma3:4b", plainModel());
    control({ {"llama_child", true}, {"chat_delay_ms", 20000} });
    auto sent = startPolish();
    ASSERT_TRUE(waitFor([this]() { return requests("dedicated", "/api/chat").size() == 1; }));
    control({ {"show_delay_ms", 20000} });
    int calls = 0;
    for (int i = 0; i < 2; ++i) dedicated().resolve(userUrl(), "gemma3:4b", [&](const DedicatedOllama::Endpoint&) { ++calls; });
    ASSERT_TRUE(waitFor([this]() { return requests("dedicated", "/api/show").last().value("model") == "gemma3:4b"; }));
    const qint64 serve = dedicated().processId();
    const qint64 llama = llamaPid();
    m_dedicated.reset();
    EXPECT_EQ(calls, 0);
    EXPECT_TRUE(gone(serve));
    EXPECT_TRUE(waitFor([&]() { return gone(llama); }, 1000));
    m_service.reset();
    pumpFor(100);
    EXPECT_EQ(calls, 0);
    EXPECT_LE(sent->calls, 1);
}

TEST_F(DedicatedOllamaTest, StopKillsAServiceThatIgnoresSigterm) {
    startUser();
    control({ {"llama_child", true}, {"ignore_term", true} });
    ASSERT_GT(resolve().generation, 0u);
    const qint64 serve = dedicated().processId();
    const qint64 llama = llamaPid();
    dedicated().stop();
    EXPECT_TRUE(gone(serve));
    EXPECT_TRUE(waitFor([&]() { return gone(llama); }, 1000));
}

TEST_F(DedicatedOllamaTest, LeftoverWithMatchingStartTimeIsStopped) {
    auto leftover = startLeftover();
    const qint64 pid = leftover->processId();
    write(statePath(), QByteArray::number(pid) + ' ' + QByteArray::number(processStartTime(pid)));
    dedicated();
    EXPECT_FALSE(QFile::exists(statePath()));
    EXPECT_TRUE(waitFor([&]() { return leftover->state() == QProcess::NotRunning && gone(llamaPid()); }));
}

TEST_F(DedicatedOllamaTest, StubbornLeftoverIsKilled) {
    auto leftover = startLeftover(true);
    const qint64 pid = leftover->processId();
    write(statePath(), QByteArray::number(pid) + ' ' + QByteArray::number(processStartTime(pid)));
    dedicated();
    EXPECT_TRUE(waitFor([&]() { return leftover->state() == QProcess::NotRunning && gone(llamaPid()); }));
}

TEST_F(DedicatedOllamaTest, OtherProcessWithTheSamePidIsLeftAlone) {
    auto leftover = startLeftover();
    const qint64 pid = leftover->processId();
    write(statePath(), QByteArray::number(pid) + ' ' + QByteArray::number(processStartTime(pid) - 1));
    dedicated().stop();
    pumpFor(200);
    EXPECT_FALSE(gone(pid));
    EXPECT_FALSE(gone(llamaPid()));
    signalProcessGroup(pid, true);
    leftover->waitForFinished();
}

TEST_F(DedicatedOllamaTest, OrphanedRunnerOfADeadServiceIsStopped) {
    auto leftover = startLeftover();
    const qint64 pid = leftover->processId();
    const qint64 started = processStartTime(pid);
    const qint64 llama = llamaPid();
    leftover->kill();
    ASSERT_TRUE(leftover->waitForFinished());
    ASSERT_FALSE(gone(llama));
    write(statePath(), QByteArray::number(pid) + ' ' + QByteArray::number(started));
    dedicated();
    EXPECT_TRUE(waitFor([&]() { return gone(llama); }));
}

TEST_F(DedicatedOllamaTest, PurgeRemovesOnlyOrphanedVariants) {
    startUser();
    setModel(kVariant, translator());
    setModel("other", QJsonObject{ {"modelfile", "FROM elsewhere\n"} });
    setModel("cloud", QJsonObject{ {"remote_host", "https://ollama.com"} });
    const auto purge = [this]() {
        const int before = requests("user", "/api/tags").size();
        dedicated().purgeOrphanVariants(userUrl());
        EXPECT_TRUE(waitFor([&]() { return requests("user", "/api/tags").size() > before; }));
        pumpFor(200);
    };

    purge();
    EXPECT_TRUE(requests("user", "/api/delete").isEmpty());

    setModel(kTranslator, QJsonValue::Null);
    control({ {"user_show_fail", "other"} });
    purge();
    EXPECT_TRUE(requests("user", "/api/delete").isEmpty());

    control({ {"user_show_fail", "cloud"} });   // 离线时查不到云端模型，不该因此一直清不掉
    purge();
    ASSERT_TRUE(waitFor([this]() { return requests("user", "/api/delete").size() == 1; }));
    EXPECT_EQ(requests("user", "/api/delete").first().value("model").toString(), kVariant);
}

TEST_F(DedicatedOllamaTest, PurgeWorksWhenNothingElseIsInstalled) {
    startUser();
    setModel(kVariant, translator());
    setModel(kTranslator, QJsonValue::Null);
    dedicated().purgeOrphanVariants(userUrl());
    EXPECT_TRUE(waitFor([this]() { return !store().contains(kVariant); }));
}

TEST_F(DedicatedOllamaTest, RequestKeepsTranslationPromptAndSendsServedName) {
    startUser();
    EXPECT_EQ(polish(), "dedicated:" + kVariant);
    const auto chats = requests("dedicated", "/api/chat");
    ASSERT_EQ(chats.size(), 1);
    EXPECT_EQ(chats.first().value("model").toString(), kVariant);
    // 发送名里没有 translate：仍要按原模型名走翻译模型的单条消息格式
    const QJsonArray messages = chats.first().value("messages").toArray();
    ASSERT_EQ(messages.size(), 1);
    EXPECT_TRUE(messages.first().toObject().value("content").toString().contains(QStringLiteral("【源文】")));
    EXPECT_TRUE(requests("user", "/api/chat").isEmpty());
}

// 自动识别语言模式靠“原文是哪种语言的口语”译准：走专用服务、出错后改发、一开始就起不来，都不能把它丢了
TEST_F(DedicatedOllamaTest, SpokenLanguageReachesTheServiceAndTheFallback) {
    startUser();
    control({ {"chat_status", 500} });
    translateSpokenFilipino();
    expectSpokenFilipino("dedicated");
    expectSpokenFilipino("user");
}

TEST_F(DedicatedOllamaTest, SpokenLanguageReachesTheUserWhenTheServiceCannotStart) {
    startUser();
    control({ {"exit_on_start", true} });
    translateSpokenFilipino();
    EXPECT_TRUE(requests("dedicated", "/api/chat").isEmpty());
    expectSpokenFilipino("user");
}

TEST(DedicatedOllamaTags, TextOnlyVariantsAreHidden) {
    const QByteArray json = QJsonDocument(QJsonObject{ {"models", QJsonArray{
        QJsonObject{ {"name", "qwen3:8b"} }, QJsonObject{ {"name", kVariant} } }} }).toJson();
    EXPECT_EQ(OpenAiProvider::parseOllamaTags(json), QStringList{ "qwen3:8b" });
    EXPECT_TRUE(DedicatedOllama::isTextOnlyVariant(kVariant));
    EXPECT_FALSE(DedicatedOllama::isTextOnlyVariant(kTranslator));
}
