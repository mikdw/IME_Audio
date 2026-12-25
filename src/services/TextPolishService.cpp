#include "TextPolishService.h"
#include "textpolish/TextPolishProvider.h"
#include "textpolish/TextPolishPrompts.h"
#include "textpolish/GeminiProvider.h"
#include "textpolish/OpenAiProvider.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QTimer>

#include "utils/Logger.h"

TextPolishService::TextPolishService(QNetworkAccessManager* networkManager, QObject* parent)
    : QObject(parent), m_manager(networkManager) {
}

std::unique_ptr<TextPolishProvider> TextPolishService::createProvider(const RequestParams& params) const {
    if (m_providerFactory) return m_providerFactory(params);
    return createTextPolishProvider(params);
}

TextPolishService::RequestParams TextPolishService::paramsFor(const PolishConfig& config) {
    const EngineSettings engine = config.current();
    RequestParams params;
    params.aiEngine = config.engine;
    params.apiKey = engine.key;
    params.customUrl = engine.url;
    params.model = engine.model;
    params.allowSelfSigned = config.allowSelfSigned;
    params.style = config.aiStyle;
    params.customPrompt = config.prompt;
    params.aiVocab = config.vocab;
    return params;
}

// 固定取 Gemini 那份设置：带上当前润色引擎的地址会把语音发到别处
TextPolishService::RequestParams TextPolishService::geminiSpeechParams(const AppConfig& config) {
    PolishConfig gemini = config.polish;
    gemini.engine = AiEngine::Gemini;
    RequestParams params = paramsFor(gemini);
    if (!config.geminiKey.trimmed().isEmpty()) params.apiKey = config.geminiKey.trimmed();
    params.replaceRules = config.replaceRules;
    return params;
}

TextPolishService::Capabilities TextPolishService::capabilities(AiEngine aiEngine) const {
    // 本地离线翻译不是云端 provider：不润色、只翻译，没有连接测试和模型列表
    if (aiEngine == AiEngine::Local) return { false, true, false, false };

    RequestParams params;
    params.aiEngine = aiEngine;
    const auto provider = createProvider(params);
    if (!provider) return {};
    return { provider->canPolish(), provider->canTranslate(),
             provider->canTest(), provider->canFetchModels() };
}

void TextPolishService::polishText(const QString& inputText, const RequestParams& params, PolishCallback done) {
    if (params.aiEngine == AiEngine::Local) {
        done(true, inputText, {});
        return;
    }

    auto provider = createProvider(params);
    if (!provider) {
        LOG_WARN("AI request failed: no provider for the selected engine");
        done(false, {}, QStringLiteral("未找到可用的润色引擎"));
        return;
    }

    const bool hasTranslation = TextPolishPrompts::hasTranslationTarget(params.targetLang);
    if (params.translateOnly && !(provider->canTranslate() && hasTranslation)) {
        LOG_WARN("AI translation failed: engine cannot translate or no target language");
        done(false, {}, QStringLiteral("当前 AI 引擎不支持翻译或未设置目标语言"));
        return;
    }

    if (!provider->canPolish() && !(provider->canTranslate() && hasTranslation)) {
        done(true, inputText, {});
        return;
    }

    if (params.aiEngine != AiEngine::Ollama || params.model.trimmed().isEmpty() || !m_dedicated) {
        send(inputText, params, std::move(done));
        return;
    }

    QPointer<TextPolishService> self(this);
    m_dedicated->resolve(params.customUrl, params.model,
        [self, dedicated = m_dedicated, inputText, params, done = std::move(done)](const DedicatedOllama::Endpoint& endpoint) {
        if (!self) return;
        if (endpoint.generation == 0) {
            self->sendToUserOllama(inputText, params, done);
            return;
        }
        RequestParams target = params;
        target.customUrl = endpoint.baseUrl;
        target.servedModel = endpoint.servedModel;
        auto status = std::make_shared<int>(0);
        target.onHttpStatus = [status](int code) { *status = code; };
        // 去掉 think 字段重试、连接断开重发时会再调，只能算一句
        target.onSent = [dedicated, endpoint, sent = std::make_shared<bool>(false)]() {
            if (dedicated && !std::exchange(*sent, true)) dedicated->requestSent(endpoint);
        };
        self->send(inputText, target,
            [self, dedicated, endpoint, status, inputText, params, done](bool success, const QString& text, const QString& error) {
            if (dedicated) dedicated->reportResult(endpoint, success, *status);
            if (success || !self) {
                done(success, text, error);
                return;
            }
            // 专用服务出错不能丢句子：按原参数在用户自己的 Ollama 上重试一次
            self->sendToUserOllama(inputText, params, done);
        });
    });
}

void TextPolishService::sendToUserOllama(const QString& inputText, const RequestParams& params, PolishCallback done) {
    if (m_dedicated) m_dedicated->userRequestStarted(params.customUrl, params.model);
    send(inputText, params, [dedicated = m_dedicated, url = params.customUrl, model = params.model, done = std::move(done)](
                                bool success, const QString& text, const QString& error) {
        if (dedicated) dedicated->userRequestFinished(url, model);
        done(success, text, error);
    });
}

void TextPolishService::setDedicatedOllama(DedicatedOllama* dedicated) {
    m_dedicated = dedicated;
}

void TextPolishService::send(const QString& inputText, const RequestParams& params, PolishCallback done) {
    auto provider = createProvider(params);
    if (!provider) {
        done(false, {}, QStringLiteral("未找到可用的润色引擎"));
        return;
    }
    provider->polish(inputText, params, m_manager, [done = std::move(done)](bool success, QString text, QString error) {
        done(success, text, error);
    });
}

void TextPolishService::testConnection(const RequestParams& params) {
    auto provider = createProvider(params);
    if (!provider || !provider->canTest()) {
        emit connectionTested(false, QStringLiteral("该后端不支持连接测试"));
        return;
    }
    provider->test(params, m_manager, [this](bool success, QString message) {
        emit connectionTested(success, message);
    });
}

void TextPolishService::checkModel(const RequestParams& params, ModelCheckCallback done) {
    if (params.aiEngine != AiEngine::OpenWebUi) {
        done(ModelCheck::Unknown);
        return;
    }
    auto provider = createProvider(params);
    if (!provider || !provider->canFetchModels()) {
        done(ModelCheck::Unknown);
        return;
    }
    // 预检不能拖住开始转录：超时按"不知道"处理，晚到的列表结果直接忽略
    auto settled = std::make_shared<bool>(false);
    auto finish = [settled, done = std::move(done)](ModelCheck check) {
        if (*settled) return;
        *settled = true;
        done(check);
    };
    QTimer::singleShot(m_precheckTimeoutMs, this, [finish]() {
        LOG_WARN("Model precheck timed out, continuing without it");
        finish(ModelCheck::Unknown);
    });
    const QString model = params.model;
    provider->fetchModels(params.customUrl, m_manager, [finish, model](bool success, QStringList models, QString) {
        const ModelCheck check = classifyModel(success, models, model);
        if (check == ModelCheck::Missing) LOG_WARN(QString("Selected model is not in the server list: %1").arg(model));
        finish(check);
    });
}

void TextPolishService::fetchModels(const RequestParams& params) {
    auto provider = createProvider(params);
    if (!provider || !provider->canFetchModels()) {
        emit modelsFetched(false, {}, QStringLiteral("后端不支持拉取模型列表"));
        return;
    }
    provider->fetchModels(params.customUrl, m_manager, [this](bool success, QStringList models, QString error) {
        emit modelsFetched(success, models, error);
    });
}
