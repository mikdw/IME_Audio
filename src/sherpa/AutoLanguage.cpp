#include "AutoLanguage.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <algorithm>
#include <array>

namespace {

// 参数来源：FLEURS 数据集的真人录音（菲律宾语、印地语、普通话、英语），裁成 1 / 1.5 / 2.5 秒短句和整句，
// 经本项目用的同一套模型识别后，取一半句子做逻辑回归拟合，另一半检验。第一项是偏置。
// 改动任何特征的定义、顺序、上限或除数，都要重新拟合。
//
// 通用模型说是中文时（zh/yue 标签），判断是不是真的中文。外语被它硬听成汉字时，通常汉字稀、夹着拉丁字母，
// 而专用模型能认出一串常用词。特征依次为：
//   1) 偏置
//   2) 每秒汉字数（上限 5，除以 5）：真中文语速下汉字密
//   3) 汉字占全部文字（汉字、假名、谚文、拉丁字母）的比例：真中文几乎是纯汉字
//   4) 专用模型的不确定度 min(1, -2×平均 log 概率)：它听不懂中文时更没把握（只有菲律宾语模型给得出这个值）
//   5) 专用模型输出里常用词的字符占比（不足 3 个词时按词数折减）：高说明其实是外语
constexpr std::array<double, 5> kTagalogZh{ -5.53, 3.35, 2.76, 4.57, -1.78 };
constexpr std::array<double, 5> kHindiZh{ -2.59, 5.52, 3.98, 0.0, -7.38 };

// 标签不是中文时，判断是英语还是外语。特征依次为：
//   1) 偏置
//   2) SenseVoice 输出里英语常用词的字符占比：真英语能拼出真词，硬凑的音节拼不出
//   3) 每秒拉丁字母数（上限 20，除以 20）：真英语输出饱满，听不懂的语言往往只吐几个字母
//   4) 拉丁字母占全部文字的比例：出现汉字、假名说明它没听懂
//   5) 专用模型的不确定度：它听不懂英语时更没把握（仅菲律宾语）
//   6) 专用模型输出里外语常用词的字符占比
//   7) 专用模型输出里英语词的比例：菲律宾语模型能照写英语词（仅菲律宾语）
//   8) 每秒外语常用词数（上限 3，除以 3）
//   9) 专用模型每秒字符数（上限 20，除以 20）
constexpr std::array<double, 9> kTagalogEn{ -2.73, -0.03, 4.24, 0.31, 2.43, -3.26, 4.93, -4.76, 0.59 };
constexpr std::array<double, 9> kHindiEn{ -1.49, 2.23, 7.36, -0.26, 0.0, -1.1, 0.0, -6.34, -2.29 };

QSet<QString> wordSet(const char* words)
{
    const QStringList list = QString::fromUtf8(words).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    return QSet<QString>(list.begin(), list.end());
}

// 常用功能词、代词、敬语和高频词，手写，不取自拟合与检验用的语料
const QSet<QString>& tagalogWords()
{
    static const QSet<QString> words = wordSet(
    "akin ako alam aming ang ano anong araw at ating ay ba bakit bansa bawat bilang bukas dahil "
    "dalawa dalawang dapat din dito diyan doon ganito ganyan gusto habang hanggang hindi iba "
    "ibang ikaw ilan inyong isa isang ito iyo iyon ka kahapon kahit kailan kami kanila kanilang "
    "kanyang kapag kasi kay kaya kayo ko kung lahat lamang lang maging magkano malaking maliit "
    "marami maraming mas may mayroon meron mga mo mula na naging naman namin nang nasa natin ng "
    "ngayon ni nila nina ninyo niya noon noong nyo opo oras pa paano pag para pero pinaka po "
    "puwede pwede rin sa saan sabi si sila sina sinabi sino siya tao taon taong tatlo tatlong "
    "tayo tungkol upang wala walang yun yung ");
    return words;
}

const QSet<QString>& hindiWords()
{
    static const QSet<QString> words = wordSet(
    "अगर अधिक अन्य अपने अब आज आप आपका आपको इन इस इसकी इसके इसे उन उनकी उनके उस उसकी उसके एक एवं "
    "ऐसा ऐसे और कई कब कर करता करती करते करना करने कल कहा कहाँ का कारण कि किया किसी की कुछ के "
    "कैसे को कोई कौन क्या क्योंकि गई गए गया चाहिए जब जा जिस जिसमें जिससे जी जैसे जो ठीक तक तथा "
    "तरह तो था थी थीं थे दिए दिन दिया दी दूसरे द्वारा धन्यवाद नमस्ते नहीं ने पर पहले फिर बहुत "
    "बाद बारे बीच भी मुझे में मेरा मेरी मैं यदि यह यहाँ या रहता रहते रहा रही रहे रूप लिए लिया "
    "ली लेकिन लोग लोगों वह वहाँ वाला वाली वाले वे सकता सकती सकते सबसे सभी समय साथ साल से हम "
    "हमारे हमें ही हुआ हुई हुए है हैं हो होता होती होते ");
    return words;
}

const QSet<QString>& englishWords()
{
    static const QSet<QString> words = wordSet(
    "a about after against all also an and another any are as at back be because been before "
    "being between both but by came can come could day did do don't down each even first for "
    "from get go good great had has have he hello her here him his how i'm if in into is it "
    "it's its just know last let's life like little long made make many may me men might more "
    "most mr much must my never new no not now of off ok okay old on one only or other our out "
    "over own people please right said same see she should since so some state still such take "
    "than thanks that the their them then there these they this those three through time to too "
    "two under up us used very was way we we're well were what when where which while who will "
    "with work world would year years yes you your ");
    return words;
}

QStringList splitWords(const QString& text)
{
    QStringList words;
    QString word;
    for (const QChar c : text) {
        if (!c.isSpace()) {
            word += c;
        } else if (!word.isEmpty()) {
            words << word;
            word.clear();
        }
    }
    if (!word.isEmpty()) words << word;
    return words;
}

// 去掉两端的标点并转小写，才能和词表对上
QString bareWord(const QString& word)
{
    static const QString kPunct = QStringLiteral(".,?!'\"");
    qsizetype begin = 0, end = word.size();
    while (begin < end && kPunct.contains(word.at(begin))) ++begin;
    while (end > begin && kPunct.contains(word.at(end - 1))) --end;
    return word.mid(begin, end - begin).toLower();
}

// 按码点计长度，与拟合时一致
int length(const QString& s) { return int(s.toUcs4().size()); }

struct Script {
    int han = 0, kana = 0, hangul = 0, latin = 0;
    int total() const { return han + kana + hangul + latin; }
};

bool isHan(char16_t u) { return u >= 0x4E00 && u <= 0x9FFF; }

Script scriptOf(const QString& text)
{
    Script s;
    for (const QChar c : text) {
        const char16_t u = c.unicode();
        if (isHan(u)) ++s.han;
        else if (u >= 0x3040 && u <= 0x30FF) ++s.kana;
        else if (u >= 0xAC00 && u <= 0xD7AF) ++s.hangul;
        else if (u < 128 && c.isLetter()) ++s.latin;
    }
    return s;
}

struct Lengths {
    int all = 0;        // 全部词的字符数
    int listed = 0;     // 在词表里的词的字符数
    int count = 0;      // 在词表里的词数
};

Lengths measure(const QStringList& words, const QSet<QString>& list)
{
    Lengths r;
    for (const QString& w : words) {
        const int n = length(w);
        r.all += n;
        if (list.contains(w)) {
            r.listed += n;
            ++r.count;
        }
    }
    return r;
}

template <size_t N>
double dot(const std::array<double, N>& w, const std::array<double, N>& x)
{
    double sum = 0;
    for (size_t i = 0; i < N; ++i) sum += w[i] * x[i];
    return sum;
}

// 只有标点、符号也算没有内容
bool hasContent(const QString& text)
{
    return std::any_of(text.begin(), text.end(), [](QChar c) { return c.isLetterOrNumber(); });
}

// 印地语模型不给 log 概率，这一项恒为 0
double uncertainty(const AutoLanguage::Input& in, bool hasWords)
{
    if (in.pair != QLatin1String("tl")) return 0;
    if (!hasWords) return 0.5;
    return std::min(1.0, -(in.tokenCount > 0 ? in.meanLogProb : 0.0) * 2);
}

// SenseVoice 认为这句是中文。它偶尔把中文标成日语、韩语：中英组合里文字以汉字为主就仍算中文；
// 另两个组合要全是汉字才算（如“对对对。”），夹着假名的是没听懂的外语
bool soundsChinese(const AutoLanguage::Input& in)
{
    if (in.senseVoiceTag == QLatin1String("<|zh|>") || in.senseVoiceTag == QLatin1String("<|yue|>")) return true;
    if (in.pair == QLatin1String("en")) return AutoLanguage::scriptLanguage(in.senseVoiceText) == QLatin1String("zh");
    const Script script = scriptOf(in.senseVoiceText);
    return script.han > 0 && script.han == script.total();
}

// 组合为 tl / hi 时的判定结果：zh / en / 组合本身。score > 0 判为 zh / en，否则是组合本身
QString classify(const AutoLanguage::Input& in, double* score)
{
    const bool tagalog = in.pair == QLatin1String("tl");
    const QSet<QString>& own = tagalog ? tagalogWords() : hindiWords();
    const double secs = std::max(in.seconds, 0.3);
    const Script sv = scriptOf(in.senseVoiceText);
    const QStringList ownWords = splitWords(in.specialText);
    const Lengths special = measure(ownWords, own);
    const double ownShare = double(special.listed) / std::max(1, special.all);

    if (soundsChinese(in)) {
        const std::array<double, 5> x{
            1,
            std::min(sv.han / secs, 5.0) / 5,
            sv.total() > 0 ? double(sv.han) / sv.total() : 0,
            uncertainty(in, !ownWords.isEmpty()),
            ownShare * std::min(1.0, ownWords.size() / 3.0),
        };
        *score = dot(tagalog ? kTagalogZh : kHindiZh, x);
        return *score > 0 ? QStringLiteral("zh") : in.pair;
    }

    QStringList heard;
    for (const QString& w : splitWords(in.senseVoiceText)) heard << bareWord(w);
    const Lengths english = measure(heard, englishWords());
    double englishInSpecial = 0;
    if (tagalog) englishInSpecial = double(measure(ownWords, englishWords()).count) / std::max<qsizetype>(1, ownWords.size());
    int ownLength = 0;
    for (const QString& w : ownWords) ownLength += length(w);

    const std::array<double, 9> x{
        1,
        double(english.listed) / std::max(1, english.all),
        std::min(20.0, sv.latin / secs) / 20,
        double(sv.latin) / std::max(1, sv.total()),
        uncertainty(in, !ownWords.isEmpty()),
        ownShare,
        englishInSpecial,
        std::min(3.0, special.count / secs) / 3,
        std::min(20.0, ownLength / secs) / 20,
    };
    *score = dot(tagalog ? kTagalogEn : kHindiEn, x);
    return *score > 0 ? QStringLiteral("en") : in.pair;
}

}

namespace AutoLanguage {

QStringList modelsFor(const QString& pair)
{
    if (!isPair(pair)) return {};
    QStringList repos{ QStringLiteral("csukuangfj/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-2024-07-17") };
    if (pair == QLatin1String("tl")) repos << QStringLiteral("LukeJacob2023/sherpa-onnx-stt_tl_fastconformer_hybrid_large");
    if (pair == QLatin1String("hi")) repos << QStringLiteral("parismitaglobalsolutions/indicconformer-sherpa-onnx@hi");
    return repos;
}

int downloadSizeMb(const QString& repoId)
{
    // 模型登记表里只有 GPU 版填了大小，这里按实际下载到的文件写死
    if (repoId.contains(QLatin1String("sense-voice"))) return 240;
    if (repoId.contains(QLatin1String("stt_tl_fastconformer"))) return 477;
    if (repoId.contains(QLatin1String("indicconformer"))) return 198;
    return 0;
}

Decision decide(const Input& in)
{
    if (!isPair(in.pair)) return {};
    const bool general = hasContent(in.senseVoiceText);
    const bool special = in.pair != QLatin1String("en") && hasContent(in.specialText);
    if (!general && !special) return {};

    // 按通用模型的标签取 zh 或 en
    const QString byTag = soundsChinese(in) ? QStringLiteral("zh") : QStringLiteral("en");
    if (in.pair == QLatin1String("en")) return { byTag, in.senseVoiceText };

    double score = 0;
    const QString language = classify(in, &score);
    // 判定要用的那份文字是空的，退到另一份上，免得整句丢掉
    if (language == in.pair) {
        if (special) return { language, in.specialText, score };
        return { byTag, in.senseVoiceText, score };
    }
    if (general) return { language, in.senseVoiceText, score };
    return { in.pair, in.specialText, score };
}

QString scriptLanguage(const QString& text)
{
    // 一个汉字算一个单位，其它文字按词算：夹着几个英文词的中文句子仍是中文
    int han = 0, words = 0;
    bool inWord = false;
    for (const QChar c : text) {
        if (isHan(c.unicode())) {
            ++han;
            inWord = false;
        } else if (c.isLetterOrNumber() || c.isMark()) {
            if (!inWord) ++words;
            inWord = true;
        } else if (c != QLatin1Char('\'')) {
            inWord = false;
        }
    }
    return han > words ? QStringLiteral("zh") : QStringLiteral("en");
}

void addLogProbs(const QByteArray& json, double* sum, int* count)
{
    const QJsonArray values = QJsonDocument::fromJson(json).object().value(QLatin1String("ys_log_probs")).toArray();
    for (const QJsonValue& v : values) {
        *sum += v.toDouble();
        ++*count;
    }
}

}
