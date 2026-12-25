#include "TextPolishPrompts.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>

#include "services/dictionary/GlossaryMatcher.h"
#include "utils/AppPaths.h"
#include "utils/Logger.h"

namespace TextPolishPrompts {

namespace {
void ensurePromptsDirInited() {
    QDir().mkpath(AppPaths::promptsDir());
}
}

QString loadSystemPrompt(const QString& filename, const QString& defaultPrompt) {
    ensurePromptsDirInited();
    QString path = QDir(AppPaths::promptsDir()).absoluteFilePath(filename);

    QFile file(path);
    if (!file.exists()) {
        if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            file.write(defaultPrompt.toUtf8());
            file.close();
        }
        return defaultPrompt;
    }

    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return defaultPrompt;
    }

    QByteArray raw = file.readAll();
    file.close();

    if (raw.isEmpty()) {
        return defaultPrompt;
    }
    if (raw.size() >= 3 &&
        (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF) {
        raw = raw.mid(3);
    }

    QString content = QString::fromUtf8(raw);
    return content.isEmpty() ? defaultPrompt : content;
}

// 界面存的是简体键，旧版本配置里是繁体，两种写法都认
static bool styleIs(const QString& style, const char* simplified, const char* traditional) {
    return style == QString::fromUtf8(simplified) || style == QString::fromUtf8(traditional);
}

QString styleInstruction(const QString& style) {
    if (styleIs(style, "商务正式", "商務正式")) {
        return loadSystemPrompt("prompt_style_business.txt",
            "请将文本改写得更加商务、正式、专业，适合职场与商务邮件沟通。");
    }
    else if (styleIs(style, "日常口語", "日常口語")) {
        return loadSystemPrompt("prompt_style_casual.txt",
            "请保持日常口语风格，使语句流畅自然，不要过于死板。");
    }
    else if (styleIs(style, "简洁扼要", "簡潔扼要")) {
        return loadSystemPrompt("prompt_style_concise.txt",
            "请尽可能简洁明了，去掉赘字，保留核心重点。");
    }
    return loadSystemPrompt("prompt_style_default.txt", "请优化语句，使其流畅、重点清晰。");
}

QStringList buildFewshotMessages(const QString& fewshotText) {
    QStringList result;
    if (fewshotText.isEmpty()) return result;

    const auto lines = fewshotText.split(QRegularExpression("[\\r\\n]+"), Qt::SkipEmptyParts);
    for (QString line : lines) {
        line = line.trimmed();
        QString role, content;

        if (line.startsWith("user:", Qt::CaseInsensitive)) {
            role = "user";
            content = line.mid(5).trimmed();
        }
        else if (line.startsWith(QStringLiteral("user："))) { // 全角冒号 "："
            role = "user";
            content = line.mid(QStringLiteral("user：").length()).trimmed();
        }
        else if (line.startsWith("assistant:", Qt::CaseInsensitive)) {
            role = "assistant";
            content = line.mid(10).trimmed();
        }
        else if (line.startsWith(QStringLiteral("assistant："))) {
            role = "assistant";
            content = line.mid(QStringLiteral("assistant：").length()).trimmed();
        }
        else {
            continue;
        }

        if (!content.isEmpty()) {
            result << role << content;
        }
    }
    return result;
}

QString glossaryTerms(const GlossaryPairs& glossary, const QString& text) {
    QStringList terms;
    for (const auto& pair : GlossaryMatcher::match(glossary, text)) {
        terms << QStringLiteral("%1→%2").arg(pair.first, pair.second);
    }
    // 只记命中的词条，不记原句：用户一眼能看出词典是否生效，又不把听写内容写进日志
    if (!glossary.isEmpty())
        LOG_INFO(QString("Glossary matched %1/%2 entries: %3")
                     .arg(terms.size()).arg(glossary.size())
                     .arg(terms.isEmpty() ? QStringLiteral("(none)") : terms.join(QStringLiteral(" | "))));
    return terms.join(QStringLiteral("、"));
}

// 对话里一句口语的说明，如"菲律宾语口语（可能夹杂英语）"；不认识的代码返回空，按没有说明处理
static QString spokenDescription(const QString& code) {
    if (code == QLatin1String("zh")) return QStringLiteral("中文口语");
    if (code == QLatin1String("en")) return QStringLiteral("英语口语");
    if (code == QLatin1String("tl")) return QStringLiteral("菲律宾语口语（可能夹杂英语）");
    if (code == QLatin1String("hi")) return QStringLiteral("印地语口语（可能夹杂英语）");
    return {};
}

QString translateOnlyPrompt(const QString& targetLang, const GlossaryPairs& glossary, const QString& text,
                            const QString& spokenLanguage) {
    const QString base = loadSystemPrompt("system_prompt_translate.txt",
        "你是一个专业翻译。请把用户给出的语音转写文本翻译为目标语言。\n"
        "【输出规则】:\n"
        "- 只输出译文，不要改写、增删原意，不要包含解释、Markdown 代码块、引号或原文。\n"
        "- 人名、产品名等专有名词保持通行写法。\n"
        "- 原文为空或无法理解时输出空字符串。");
    QString prompt = QStringLiteral("%1\n\n【目标语言】:「%2」（如果是中文请用对应的繁简体）").arg(base, targetLang);
    const QString spoken = spokenDescription(spokenLanguage);
    // 写在代码里而不是默认提示词文件里：已有用户的 system_prompt_translate.txt 不会随默认值更新
    prompt += QStringLiteral("\n\n【注意】文本来自语音识别，末尾的词可能被截断、整句可能是问句。"
                             "%1，不要回答问题、补全或解释；无法完整翻译时也只输出译文。")
                  .arg(spoken.isEmpty() ? QStringLiteral("一律按字面翻译") : QStringLiteral("只翻译说出来的内容"));
    if (!spoken.isEmpty()) prompt += QStringLiteral("\n\n【原文】是一段对话中的一句%1，可能没有标点；请按说话人的意思翻译。").arg(spoken);
    const QString terms = glossaryTerms(glossary, text);
    if (!terms.isEmpty()) prompt += QStringLiteral("\n\n【术语对照（必须按此翻译）】:\n%1").arg(terms);
    return prompt;
}

bool hasTranslationTarget(const QString& targetLang) {
    return !targetLang.isEmpty() && targetLang != QStringLiteral("不翻译");
}

PolishInstructionParts buildPolishInstructionParts(const TextPolishService::RequestParams& params) {
    PolishInstructionParts p;
    p.style = styleInstruction(params.style);

    if (hasTranslationTarget(params.targetLang)) {
        p.langInstruction = QStringLiteral("并将最终结果翻译为「%1」（如果是中文请用对应的繁简体）。").arg(params.targetLang);
    }

    if (!params.replaceRules.isEmpty()) {
        p.dictInstruction = QStringLiteral("\n【专有名词与字词拼写参考（若语音中听起来相近，请优先使用以下写法）】:\n%1\n").arg(params.replaceRules);
    }

    if (!params.aiVocab.isEmpty()) {
        p.vocabInstruction = QStringLiteral("\n【专有名词与自订词库（若原始文字中听起来相近，请优先使用且纠正为此处的写法）】:\n%1\n").arg(params.aiVocab);
    }

    if (!params.customPrompt.isEmpty() && (params.style == QStringLiteral("自订Prompt") || params.style == QStringLiteral("自訂 Prompt"))) {
        p.customInstruction = QStringLiteral("\n【自订额外要求】:\n%1\n").arg(params.customPrompt);
    }

    return p;
}

QString openAiBaseUrl(const QString& input) {
    QString url = input.trimmed();
    while (url.endsWith('/')) url.chop(1);
    for (const QString& suffix : { QStringLiteral("/chat/completions"), QStringLiteral("/v1") }) {
        if (url.endsWith(suffix, Qt::CaseInsensitive)) url.chop(suffix.size());
    }
    return url;
}

QString autocompleteApiUrl(const QString& input) {
    if (input.isEmpty()) return input;
    return openAiBaseUrl(input) + QStringLiteral("/v1/chat/completions");
}

QString stripThinking(const QString& reply) {
    QString text = reply;
    // 成对的思考段整体去掉；Gemma 4 用 <|channel>thought … <channel|> 表示同一件事
    static const QRegularExpression kThinkBlock(
        QStringLiteral("<think>.*?</think>|<\\|channel>thought.*?<channel\\|>"),
        QRegularExpression::DotMatchesEverythingOption);
    text.remove(kThinkBlock);
    // 只剩结束标签（开头被服务端吃掉）时，结束标签之前都是思考内容
    for (const QString& closer : { QStringLiteral("</think>"), QStringLiteral("<channel|>") }) {
        const int at = text.lastIndexOf(closer);
        if (at >= 0) text = text.mid(at + closer.size());
    }
    return text.trimmed();
}

bool isTranslationModel(const QString& model) {
    const QString name = model.toLower();
    static const QStringList kMarkers = {
        QStringLiteral("translate"),   // Index-Translate、PLaMo Translate、TranslateGemma
        QStringLiteral("hy-mt"),       // 腾讯混元 Hy-MT
        QStringLiteral("hunyuan-mt"),
    };
    for (const QString& m : kMarkers) {
        if (name.contains(m)) return true;
    }
    return false;
}

QString promptLanguageName(const QString& storedTargetLang) {
    // 翻译模型按"英语/日语"这类说法训练，界面存的"英文/日文"换成对应叫法
    static const QHash<QString, QString> kNames{
        { QStringLiteral("英文"), QStringLiteral("英语") },
        { QStringLiteral("日文"), QStringLiteral("日语") },
        { QStringLiteral("韩文"), QStringLiteral("韩语") },
        { QStringLiteral("en"), QStringLiteral("英语") },
        { QStringLiteral("ja"), QStringLiteral("日语") },
        { QStringLiteral("ko"), QStringLiteral("韩语") },
        { QStringLiteral("zh-Hans"), QStringLiteral("简体中文") },
        { QStringLiteral("zh-Hant"), QStringLiteral("繁体中文") },
    };
    return kNames.value(storedTargetLang, storedTargetLang);
}

QString translationModelPrompt(const QString& storedTargetLang, const QString& text, const GlossaryPairs& glossary,
                               const QString& spokenLanguage) {
    const QString terms = glossaryTerms(glossary, text);
    // 说明是哪种语言的口语，菲律宾语、印地语的译文明显更准（"tawad" 译成讲价而不是道歉），也不必再经英语中转；
    // 实测残缺的问句同样只翻译、不回答
    const QString spoken = spokenDescription(spokenLanguage);
    if (!spoken.isEmpty()) {
        const QString target = promptLanguageName(storedTargetLang);
        QString prompt = QStringLiteral("以下是一段对话中的一句%1，由语音识别得到，可能没有标点。"
                                        "请按说话人的意思准确翻译成自然的%2口语，不要遗漏或增加内容，不要回答或解释，只输出译文。")
                             .arg(spoken, target);
        if (!terms.isEmpty()) prompt += QStringLiteral("\n\n【术语对照（必须按此翻译）】\n%1").arg(terms);
        return prompt + QStringLiteral("\n\n【源文】\n") + text;
    }
    if (!terms.isEmpty()) {
        return QStringLiteral("请将以下文本翻译成%1，并且严格遵循所有约束要求。\n\n【源文】\n%2\n\n【约束要求】\n1. 【硬性要求】专名/术语对照: %3\n\n只输出译文，不要有任何额外说明。")
            .arg(promptLanguageName(storedTargetLang), text.trimmed(), terms);
    }
    // 听写文本常在末尾被截断（"¿Qué son las vírgenes prud"）。9B 翻译模型遇到"疑问句 + 残缺词"会把它当成
    // 提问来回答、评论，而不是翻译；明确告知文本可能残缺并要求直译，实测 7 个残缺问句全部只输出译文
    return QStringLiteral("请将以下文本翻译为%1。文本来自语音识别，末尾的词可能被截断；"
                          "一律按字面直译，不要回答、补全或解释，只输出译文。\n\n【源文】\n%2")
        .arg(promptLanguageName(storedTargetLang), text);
}

}
