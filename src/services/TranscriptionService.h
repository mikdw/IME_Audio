#pragma once
#include <QObject>
#include <QString>
#include "config/AppConfig.h"
#include "TextPolishService.h"
#include "TextPostProcessor.h"
#include "interfaces/workflow_interfaces.h"
#include "hotword/HotwordSelector.h"
#include "hotword/HomophoneMatcher.h"
#include "textpolish/AiJobTracker.h"
#include "utils/OrderedResults.h"
#include <QQueue>
#include <QHash>
#include <QThreadPool>
#include <optional>
#include <QSet>
#include <functional>

class TranslationService;

// @brief  
// 统一转录入口：根据 backend 类型分发到 Groq / Sherpa / Gladia / Gemini
class TranscriptionService : public ITranscription {
    Q_OBJECT
public:
    explicit TranscriptionService(QNetworkAccessManager* networkManager, 
                                  ISherpaRecognizer* sherpaManager,
                                  TextPolishService* textPolishService,
                                  TranslationService* translationService,
                                  const AppConfig& config,
                                  QObject *parent = nullptr);

    void transcribe(const QByteArray& pcmData, int sampleRate, int channels, int bitsPerSample);
    std::optional<quint64> nextSequence() const override { return m_results.next(); }

    using KeyTestCallback = std::function<void(bool ok, const QString& cause)>;
    void testKey(AsrBackendKind backend, const QString& key, KeyTestCallback done);

    // 词典里的热词：识别前用实时字幕已识别出的这句话，按读音挑出相关的几个交给识别器（见 HotwordSelector）。
    // provider 返回这一句的流式文字；字幕没开时返回空，这一句就沿用加载时的全局热词
    void setHotwordEntries(const QList<HotwordSelector::Entry>& entries) {
        m_hotwordSelector.setEntries(entries);
        QStringList terms;
        for (const auto& e : entries) terms << e.text;
        m_homophones.setTerms(terms);
    }
    // provider 的两个参数：这段文字的源语言代码、目标语言的存储名
    using GlossaryProvider = std::function<QList<QPair<QString, QString>>(const QString& source, const QString& target)>;
    void setGlossaryProvider(GlossaryProvider provider) { m_glossaryProvider = std::move(provider); }
    // 按语言代码现算替换规则；只在文件转录的语言与当前设置不同时用
    using ReplaceRulesProvider = std::function<QString(const QString& language)>;
    void setReplaceRulesProvider(ReplaceRulesProvider provider) { m_replaceRulesProvider = std::move(provider); }
    void setHotwordHintProvider(std::function<QString()> provider) { m_hotwordHint = std::move(provider); }

    // 识别器对一句话返回空时用实时字幕的流式文字顶上：transcribe 时向 provider 取「这一句」的取值函数，结果回来时再取
    void setStreamTextProvider(std::function<std::function<QString()>()> provider) { m_streamText = std::move(provider); }

    void setTimeoutMsForTest(int ms) { m_timeoutMs = ms; }

    void setFileMode(bool on) { m_fileMode = on; }
    bool fileMode() const { return m_fileMode; }
    // 每个文件开始时定下它的识别方式和识别语言（设置里的存储名），中途改设置不影响它：
    // 模型装没装、要不要加载都是按开始时的设置定的，译文方向和替换规则也得跟着文件走
    void setFileRecognition(AsrBackendKind backend, const QString& languageModel) {
        m_fileBackend = backend;
        m_fileLanguage = languageModel;
    }

    // 文件转录的译文：开关和目标语言沿用听写的翻译设置。
    // 本地离线翻译引擎走 TranslationService，云端引擎（需开启 AI 增强）发只翻译的请求。
    // 文件模式下转录结果本身保持原文，译文只经这里另外生成
    using TranslateCallback = std::function<void(bool ok, const QString& text, const QString& error)>;
    bool fileTranslationActive() const;
    // 开始转录前确认 Open WebUI 的翻译模型还在服务端。翻译没开、不是 Open WebUI、列表拿不到时都回 Unknown/Ok，
    // 不拦截；只有"列表拿到了而模型不在里面"回 Missing，由调用方提示用户重选（配置不动）。回调只触发一次
    using ModelCheckCallback = std::function<void(ModelCheck check, const QString& model)>;
    void checkTranslationModel(ModelCheckCallback done, bool forFile = false);
    QString fileTranslationTarget() const { return m_config.polish.activeTargetLang(); }
    // 请求排队发出（同时在途数有上限）：整部视频、多个文件的句子一次涌进来时，不排队会让本地后端
    // 后面的请求在队列里等满 30 秒超时，云端则撞上限流，这些句子都会没有译文
    void translateForFile(const QString& text, TranslateCallback done);
    // 译成指定语言（朗读框用），不受听写目标语言限制
    void translateTo(const QString& text, const QString& target, TranslateCallback done);

signals:
    void fileSegmentFinished(bool success, const QString &rawText,
                             const QString &finalText, const QString &errorMsg);
    void enhancementFailed(const QString& cause, bool fileMode);
    void translationFailed(const QString& cause);

private:
    // 一次转录请求。云端请求是并发的，结果可能乱序回来，按 seq 排好再发出；
    // fileMode 在提交时定下，避免结果到达时模式已切换、文件转录结果被注入前台窗口
    struct Ticket {
        quint64 seq = 0;
        bool fileMode = false;
        std::function<QString()> streamText;   // 空：这一句不用流式文字兜底
        bool autoLanguage = false;             // 提交时处于自动识别语言模式
        QString language;                      // 该模式下识别出的语言代码；普通模式为空
        QString textLanguage;                  // 译过之后交付文字的语言；空 = 还是 language
    };
    struct Result {
        bool success = false;
        QString rawText, finalText, errorMsg;
        bool fileMode = false;
        QString sourceText;
        quint64 seq = 0;
        QString language;
    };
    // 网络请求无响应时的兜底，否则一句卡住会挡住后面所有结果；要长于上传加 Gladia 最多约 60 秒的轮询
    static constexpr int kNetworkTimeoutMs = 150 * 1000;
    int m_timeoutMs = kNetworkTimeoutMs;   // 只有测试会改

    void finish(const Ticket& t, bool success, const QString& rawText, const QString& errorMsg);
    void completeResult(const Ticket& t, bool success, const QString& rawText,
                        const QString& finalText, const QString& errorMsg, const QString& sourceText = {});
    void armTimeout(const Ticket& t);

    void transcribeGroq(const QByteArray &wavBytes, const Ticket& t);
    void transcribeGladia(const QByteArray &wavBytes, const Ticket& t);
    void submitGladiaTranscription(const QString &audioUrl, const Ticket& t);
    void pollGladiaResult(const QString &resultUrl, int attempt, const Ticket& t);
    void transcribeGemini(const QByteArray &wavBytes, const Ticket& t);
    void onSherpaTranscribed(bool ok, const QString& text, const QString& err, const QString& language);
    void runAiStages(const Ticket& t, const QString& text);
    // 自动识别语言模式：中文译成英语，其它语言译成简体中文
    void runAutoTranslation(const Ticket& t, const QString& text);
    void runAiPolish(const Ticket& t);
    void onAiPolishDone(const Ticket& t, bool ok, const QString& polished, const QString& error);
    void runAiTranslation(const Ticket& t);
    void onAiTranslateDone(const Ticket& t, bool ok, const QString& translated, const QString& error);
    void finishAiJob(const Ticket& t, const QString& text, bool translated);
    void showSourceFirst(quint64 seq, const QString& text, const QString& language = {});

    static QByteArray buildWavBytes(const QByteArray& pcmData, int sampleRate, int channels, int bitsPerSample);
    // language 是这段文字的语言，决定怎么加标点；空 = 手动选的识别语言
    // translated：文字是译文，“嗯”“啊”是对方说的话，不当口头语删
    QString postProcess(const QString &rawText, bool fileMode, const QString &language, bool translated);

    TextPostProcessor* m_textProcessor;
    bool m_fileMode = false;
    std::optional<AsrBackendKind> m_fileBackend;   // 空 = 跟随设置
    QString m_fileLanguage;                        // 同上
    OrderedResults<Result> m_results;
    QQueue<Ticket> m_sherpaTickets;
    // 本地识别的提交队列。音量归一化和按读音挑热词要几十到几百毫秒（词典大、字幕长时），放在界面线程会让
    // 悬浮窗动画每切一句就断一截，所以交给单线程池算；但识别结果靠 m_sherpaTickets 按提交顺序对号，
    // 提交给 SherpaManager 必须保持调用 transcribe 的顺序，哪怕后面一句不需要挑热词、先算完了也要排队等前一句
    struct SherpaJob {
        QByteArray pcm;
        int sampleRate = 0;
        std::optional<QString> hotwords;
    };
    void flushSherpaJobs();
    OrderedResults<SherpaJob> m_sherpaPrep;
    QThreadPool m_prepPool;
    HotwordSelector m_hotwordSelector;
    HomophoneMatcher m_homophones;
    std::function<QString()> m_hotwordHint;
    std::function<std::function<QString()>()> m_streamText;
    GlossaryProvider m_glossaryProvider;
    ReplaceRulesProvider m_replaceRulesProvider;
    QString configuredSourceCode(bool fileMode = false) const;

    // 云端 AI 阶段进行中的句子：回调与超时兜底谁先 take 谁收尾，迟到的一方直接忽略
    AiJobTracker m_aiJobs;
    // 序号 → 云端翻译前的文字：finish 取走，随结果一起交给实时转录页的右栏
    QHash<quint64, QString> m_translationSources;
    struct FileTranslateJob {
        QString text;
        QString source;   // 入队时定下：排到时这一批可能已经结束
        TranslateCallback done;
    };
    void pumpFileTranslations();
    void dispatchFileTranslation(const QString& text, const QString& source, const QString& target, TranslateCallback done);
    QQueue<FileTranslateJob> m_fileTranslateQueue;
    int m_fileTranslateInFlight = 0;
    QSet<quint64> m_pendingShown;     // 已经把原文先交给界面、还没发"翻译结束"的序号
    QSet<quint64> m_translating;      // 翻译中的序号；翻译服务有自己的超时，别被识别兜底抢先判失败

    const AppConfig& m_config;
    QNetworkAccessManager* m_manager;
    TextPolishService* m_textPolishService;
    TranslationService* m_translationService;
    ISherpaRecognizer *m_sherpaManager;
};