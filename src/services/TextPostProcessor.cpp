#include "TextPostProcessor.h"
#include "TermsLibraryManager.h"
#include <QRegularExpression>

TextPostProcessor::TextPostProcessor(QObject *parent) : QObject(parent) {}

void TextPostProcessor::setReplaceRules(const QString& rules) {
    m_replaceRules = rules;
}

void TextPostProcessor::setLanguage(const QString& lang) {
    m_language = lang;
}

QString TextPostProcessor::postProcess(const QString& rawText) {
    QString text = rawText;
    text = stripLeadingPunctuation(text);
    text = TermsLibraryManager::applyReplaceRules(text, m_replaceRules);
    const bool dictatedChinese = m_autoPunctuation && m_language == QStringLiteral("zh");
    if (dictatedChinese && !m_keepFillers) text = removeChineseFillers(text);
    if (m_autoPunctuation) {
        text = addAutoPunctuation(text, m_language);
    }
    return text.trimmed();
}

// LLM 型识别器（Qwen3-ASR 等）开头音节被 VAD 削掉或能量很弱时，会把首字吐成「，」「。」之类的标点，
// 句首不可能是这些标点，直接剥掉；字符本身已无法找回。阿拉伯语 ،؛؟۔ 与印地语 ।॥ 也算；「¿」「¡」、引号、括号是合法句首，不动；
// 逗号/句点后紧跟数字（.5、,5）视为小数，保留。
QString TextPostProcessor::stripLeadingPunctuation(const QString& text) {
    static const QRegularExpression kLeading(QStringLiteral(
        "^(?:[\\s，。、！？；：…،؛؟۔।॥]|[,.!?;:](?!\\d))+"));
    QString out = text;
    out.remove(kLeading);
    return out;
}

namespace {
QString removeFillersInSpan(const QString& span) {
    static const QRegularExpression kFiller(QStringLiteral("[嗯呃]+[，、,]?"));
    static const QRegularExpression kStandaloneAh(QStringLiteral("(?<![\\p{L}\\p{N}])啊+(?:[，、,。]|$)"));
    static const QRegularExpression kRepeatedComma(QStringLiteral("([，、])[，、]+"));
    static const QRegularExpression kCommaBeforeStop(QStringLiteral("[，、]+([。！？])"));

    QString out = span;
    out.remove(kFiller);
    out.remove(kStandaloneAh);
    out.replace(kRepeatedComma, QStringLiteral("\\1"));
    out.replace(kCommaBeforeStop, QStringLiteral("\\1"));
    return out;
}
}

// 引号内是对白：「嗯」「啊」是角色的台词（说道：“嗯。”），删掉会只剩“。”，所以只清引号外的口头语；
// 未闭合的“视为对白延续到段尾（Qwen 常在段尾开引号）
QString TextPostProcessor::removeChineseFillers(const QString& text) {
    static const QRegularExpression kLeadingPunct(QStringLiteral("^[\\s，、,。]+"));
    static const QChar kOpenQuote(0x201C);
    static const QChar kCloseQuote(0x201D);

    QString out;
    int pos = 0;
    while (pos < text.size()) {
        const int open = text.indexOf(kOpenQuote, pos);
        if (open < 0) {
            out += removeFillersInSpan(text.mid(pos));
            break;
        }
        out += removeFillersInSpan(text.mid(pos, open - pos));
        const int close = text.indexOf(kCloseQuote, open + 1);
        const int end = close < 0 ? text.size() : close + 1;
        out += text.mid(open, end - open);
        pos = end;
    }
    out.remove(kLeadingPunct);
    return out;
}

QString TextPostProcessor::addAutoPunctuation(const QString& text, const QString& language) {
    if (text.isEmpty()) {
        return QString();
    }

    QString finalText = text.trimmed();
    const bool shortUtterance = isShortUtterance(finalText, language);
    // 神经标点模型会给「好的」「OK」这类短语也补句号；短语多半是应答/词语，句号反而碍事，
    // 只剥默认句号，问号/感叹号是有语义的，保留
    if (shortUtterance && (finalText.endsWith(QChar(0x3002)) || finalText.endsWith(QLatin1Char('.')))) {
        finalText.chop(1);
        return finalText;
    }
    if (finalText.isEmpty() || endsWithSentencePunctuation(text)) {
        return text;
    }

    const QString suffix = pickSuffix(text, language);
    // 短语只在能判出疑问/感叹时才补标点，落到默认句号就不补
    if (shortUtterance && (suffix == QStringLiteral("。") || suffix == QStringLiteral("."))) {
        return finalText;
    }
    finalText.append(suffix);
    return finalText;
}

// 中日按有效字符数（忽略标点/空白）≤4，其余语言按单词数 ≤1，视为短语
bool TextPostProcessor::isShortUtterance(const QString& text, const QString& language) {
    const bool cjk = (language == QStringLiteral("zh") || language == QStringLiteral("ja"));
    if (cjk) {
        int count = 0;
        for (int i = 0; i < text.size(); ++i) {
            const QChar c = text.at(i);
            if (c.isLetterOrNumber()) { ++count; continue; }
            // 句中带逗号等标点的是完整分句，不算短语（末尾那一个标点除外）
            if (c.isPunct() && i != text.size() - 1) return false;
        }
        return count > 0 && count <= kShortCjkChars;
    }
    const QStringList words = text.trimmed().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    return words.size() == 1 && !words.first().chopped(1).contains(QRegularExpression(QStringLiteral("[,;:!?]")));
}

bool TextPostProcessor::endsWithSentencePunctuation(const QString& text) const {
    QString cleanText = text.trimmed();
    static const QString kClosers = QStringLiteral("\"')]}”’」』）】》");
    while (!cleanText.isEmpty() && kClosers.contains(cleanText.back())) {
        cleanText.chop(1);
    }
    if (cleanText.isEmpty()) {
        return false;
    }

    QChar lastChar = cleanText.at(cleanText.length() - 1);
    if (lastChar == '.' || lastChar == '!' || lastChar == '?' ||
        lastChar == ',' || lastChar == ';' || lastChar == ':') {
        return true;
    }

    // 阿拉伯语 ، ؛ ؟ ۔、印地语 ।॥ 同样是句末/停顿标点，否则会在已有标点后再补一个「.」
    static const QString kScriptMarks = QStringLiteral("،؛؟۔।॥");
    if (kScriptMarks.contains(lastChar)) return true;

    if (cleanText.endsWith(QStringLiteral("。")) ||
        cleanText.endsWith(QStringLiteral("！")) ||
        cleanText.endsWith(QStringLiteral("？")) ||
        cleanText.endsWith(QStringLiteral("，")) ||
        cleanText.endsWith(QStringLiteral("；")) ||
        cleanText.endsWith(QStringLiteral("："))) {
        return true;
    }
    return false;
}

QString TextPostProcessor::pickSuffix(const QString& text, const QString& language) const {
    if (text.isEmpty()) {
        return QStringLiteral(".");
    }

    QString cleanText = text.trimmed();
    if (cleanText.isEmpty()) {
        return QStringLiteral(".");
    }

    // 按识别语言而非字节猜：西语/法语等带重音字符也是非 ASCII，曾误落进中文分支吐出「。」
    // 中日用全角标点，其余语言用 ASCII 标点
    const bool useFullwidthPunctuation = (language == QStringLiteral("zh") || language == QStringLiteral("ja"));

    if (!useFullwidthPunctuation) {
        if (cleanText.endsWith(QStringLiteral("?"))) return QStringLiteral("?");
        if (cleanText.endsWith(QStringLiteral("!"))) return QStringLiteral("!");
        if (cleanText.endsWith(QStringLiteral("."))) return QStringLiteral(".");

        // 疑问词只看句首；"Do it now" 是祈使句，所以 do / have 单列
        static const QRegularExpression kQuestion(QStringLiteral(
            "^(?:(?:what|how|why|where|when|who|which) "
            "(?:is|are|was|were|do|does|did|can|could|would|will|should|have|has|time|about|many|much|long|old|far|not)\\b"
            "|(?:is|are|was|were|am|can|could|would|will|should|does|did|has) "
            "(?:i|you|he|she|it|we|they|this|that|there)\\b"
            "|(?:do|have) (?:i|you|we|they)\\b)"),
            QRegularExpression::CaseInsensitiveOption);
        if (kQuestion.match(cleanText).hasMatch()) return QStringLiteral("?");

        static const QRegularExpression kExclaim(
            QStringLiteral("\\b(?:too good|awesome|terrific|so great|so nice)$"),
            QRegularExpression::CaseInsensitiveOption);
        if (kExclaim.match(cleanText).hasMatch()) return QStringLiteral("!");

        return QStringLiteral(".");
    }

    static const QString cnQuestionSuffixes = QStringLiteral("吗么嘛呢");
    if (cnQuestionSuffixes.contains(cleanText.back())) {
        return QStringLiteral("？");
    }

    // Chinese/CJK question keywords:
    // 什么 怎么 为什么 是否 能不能 可不 要不要 有没有 哪 谁 行不
    static const QStringList cnQuestionKeywords = {
        QStringLiteral("什么"), QStringLiteral("怎么"), QStringLiteral("为什么"),
        QStringLiteral("是否"), QStringLiteral("是不是"),
        QStringLiteral("能不能"), QStringLiteral("可不"),
        QStringLiteral("要不要"), QStringLiteral("有没有"),
        QStringLiteral("行不"), QStringLiteral("哪儿"),
        QStringLiteral("哪里"), QStringLiteral("谁"),
        QStringLiteral("多少"), QStringLiteral("几点"),
        QStringLiteral("几号")
    };
    for (const QString& kw : cnQuestionKeywords) {
        if (cleanText.contains(kw)) {
            return QStringLiteral("？");
        }
    }

    static const QString cnExclaimSuffixes = QStringLiteral("啊呀哇啦");
    if (cnExclaimSuffixes.contains(cleanText.back())) {
        return QStringLiteral("！");
    }

    // Chinese/CJK exclamation keywords: 太好了 太棒了 真棒 好厉害 牛啊
    static const QStringList cnExclaimKeywords = {
        QStringLiteral("太好"), QStringLiteral("太棒"),
        QStringLiteral("真棒"), QStringLiteral("好厉害"),
        QStringLiteral("牛啊")
    };
    for (const QString& kw : cnExclaimKeywords) {
        if (cleanText.contains(kw)) {
            return QStringLiteral("！");
        }
    }

    return QStringLiteral("。");
}
