#pragma once
#include <QObject>
#include <QString>
#include <QStringList>
#include <QNetworkAccessManager>
#include <QPointer>
#include <functional>
#include <memory>
#include <utility>
#include "config/AppConfig.h"
#include "services/ollama/DedicatedOllama.h"
#include "services/textpolish/ModelPrecheck.h"

class TextPolishProvider;

class TextPolishService : public QObject {
    Q_OBJECT
public:
    struct RequestParams {
        QString apiKey;
        QString model;
        QString servedModel;          // 实际发给服务端的模型名，空则同 model；提示词、错误提示仍按 model
        QString customUrl;
        std::function<void()> onSent;           // 仅 Ollama：请求真正发出时（重试时会再调一次）
        std::function<void(int)> onHttpStatus;   // 仅 Ollama：收到结果前先告知状态码（没收到回复为 0）
        QString targetLang;
        QString spokenLanguage;       // 只翻译时：原文是对话里的一句话，填它的语言代码（zh / en / tl / hi）；空 = 不说明
        QString style;
        QString customPrompt;
        QString replaceRules;
        QString aiVocab;
        QList<QPair<QString, QString>> glossary;
        AiEngine aiEngine = AiEngine::Gemini;
        bool translateOnly = false;   // 只翻译：model 填翻译用的模型，不润色
        bool allowSelfSigned = true;
    };

    // 引擎能力：UI 据此灰显控件，服务据此决定是否真的调用引擎
    struct Capabilities {
        bool canPolish = false;
        bool canTranslate = false;
        bool canTest = false;
        bool canFetchModels = false;
    };

    using PolishCallback = std::function<void(bool success, const QString& text, const QString& error)>;
    using ProviderFactory = std::function<std::unique_ptr<TextPolishProvider>(const RequestParams&)>;

    explicit TextPolishService(QNetworkAccessManager* networkManager, QObject *parent = nullptr);

    // 结果走回调而不是信号：并发润色时，每个调用方只收到自己那一句
    void polishText(const QString& inputText, const RequestParams &params, PolishCallback done);
    // 设置后，Ollama 请求优先走专用翻译服务，失败时改走用户自己的 Ollama
    void setDedicatedOllama(DedicatedOllama* dedicated);
    void testConnection(const RequestParams &params);
    void fetchModels(const RequestParams& params);

    // 翻译开始前确认所选模型还在服务端：只对 Open WebUI 生效（它的模型随后端上下线），其余引擎直接回 Unknown。
    // 列表拿不到（服务未起、超时、认证失败）也回 Unknown，由翻译请求自己报错；回调只触发一次
    using ModelCheckCallback = std::function<void(ModelCheck check)>;
    void checkModel(const RequestParams& params, ModelCheckCallback done);
    void setPrecheckTimeoutMsForTest(int ms) { m_precheckTimeoutMs = ms; }

    Capabilities capabilities(AiEngine aiEngine) const;

    static RequestParams paramsFor(const PolishConfig& config);
    static RequestParams geminiSpeechParams(const AppConfig& config);

    void setProviderFactoryForTest(ProviderFactory f) { m_providerFactory = std::move(f); }

signals:
    void connectionTested(bool success, const QString &message);
    void modelsFetched(bool success, const QStringList &models, const QString &error);

private:
    std::unique_ptr<TextPolishProvider> createProvider(const RequestParams& params) const;
    void send(const QString& inputText, const RequestParams& params, PolishCallback done);
    void sendToUserOllama(const QString& inputText, const RequestParams& params, PolishCallback done);

    QNetworkAccessManager *m_manager;
    ProviderFactory m_providerFactory;
    int m_precheckTimeoutMs = 4000;
    QPointer<DedicatedOllama> m_dedicated;
};
