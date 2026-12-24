#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "sherpa/CaptionTokenTrack.h"

namespace {

using Tokens = std::vector<std::string>;
using Times = std::vector<float>;
using Changes = QList<std::pair<quint64, QString>>;

// 一次解码：解码到的位置和新出的字。下面的数据是 Paraformer 对合成语音的实测记录，每 9600 个采样解一次
struct Decode {
    qint64 at;
    Tokens added;
};

void feed(CaptionTokenTrack& track, Tokens& all, const std::vector<Decode>& decodes)
{
    for (const Decode& d : decodes) {
        all.insert(all.end(), d.added.begin(), d.added.end());
        track.update(all, {}, 0, d.at - 9600, d.at);
    }
}

QList<bool> starts(const QList<StreamWord>& words)
{
    QList<bool> out;
    for (const StreamWord& w : words) out << w.wordStart;
    return out;
}

}

TEST(CaptionTokenTrack, TokensAreSplitAtTheCutByTimestamp)
{
    CaptionTokenTrack track;
    track.update({ " hello", " there", " next" }, { 0.5f, 1.0f, 2.0f }, 0, 0, 40000);
    EXPECT_EQ(track.takeChanges(), (Changes{ { 0, "hello there next" } }));
    track.cut(1, 24000);   // 1.5 秒：切句时后面的字已经解出来了
    EXPECT_EQ(track.takeChanges(), (Changes{ { 0, "hello there" }, { 1, "next" } }));
}

TEST(CaptionTokenTrack, LateTokensBeforeTheCutGoToTheOlderSentence)
{
    CaptionTokenTrack track;
    track.update({ " one" }, { 0.5f }, 0, 0, 20000);
    track.takeChanges();
    track.cut(1, 24000);
    EXPECT_TRUE(track.takeChanges().isEmpty());
    track.update({ " one", " two", " three" }, { 0.5f, 1.2f, 2.0f }, 0, 20000, 40000);
    EXPECT_EQ(track.takeChanges(), (Changes{ { 0, "one two" }, { 1, "three" } }));
}

TEST(CaptionTokenTrack, PunctuationStaysWithTheWordBeforeIt)
{
    CaptionTokenTrack track;
    track.update({ " call", ".", " Today" }, { 0.5f, 1.6f, 2.0f }, 0, 0, 40000);
    track.cut(1, 24000);   // 句号的时间戳落在切点之后
    EXPECT_EQ(track.textOf(0), "call.");
    EXPECT_EQ(track.textOf(1), "Today");
}

TEST(CaptionTokenTrack, AllTextMovingToTheNewSentenceReportsTheOldOneEmpty)
{
    CaptionTokenTrack track;
    track.update({ " word" }, { 2.0f }, 0, 0, 40000);
    track.takeChanges();
    track.cut(1, 16000);
    EXPECT_EQ(track.takeChanges(), (Changes{ { 0, "" }, { 1, "word" } }));
}

TEST(CaptionTokenTrack, TimestampsAreRelativeToTheStreamBase)
{
    CaptionTokenTrack track;
    const auto words = track.update({ " hi" }, { 1.0f }, 100000, 100000, 130000);
    ASSERT_EQ(words.size(), 1);
    EXPECT_EQ(words[0].pos, 116000);
}

TEST(CaptionTokenTrack, ModelsWithoutTimestampsSpreadNewTokensOverTheDecodedRange)
{
    CaptionTokenTrack track;
    const auto words = track.update({ "你", "好" }, {}, 0, 16000, 32000);
    ASSERT_EQ(words.size(), 2);
    EXPECT_EQ(words[0].pos, 24000 - 8000);   // 出字比说话晚 0.5 秒
    EXPECT_EQ(words[1].pos, 32000 - 8000);
    const auto more = track.update({ "你", "好", "吗" }, {}, 0, 32000, 41600);
    ASSERT_EQ(more.size(), 1);
    EXPECT_EQ(more[0].pos, 41600 - 8000);
}

// 换流后的空结果看不出模型类型：之前的分词仍按 Paraformer 的规则拼
TEST(CaptionTokenTrack, AnEmptyResultKeepsTheJoiningRules)
{
    CaptionTokenTrack track;
    track.update({ "mor@@", "ning" }, {}, 0, 0, 16000);
    track.newStream();
    track.update({}, {}, 16000, 16000, 25600);
    EXPECT_EQ(track.textOf(0), "morning");
}

// 前移的位置不能早于这条识别流的开头，否则会算到换流之前那一句
TEST(CaptionTokenTrack, EstimatedPositionsStartNoEarlierThanTheStream)
{
    CaptionTokenTrack track;
    const auto words = track.update({ "好" }, {}, 32000, 32000, 35200);
    EXPECT_EQ(words[0].pos, 32000);
}

// 下一句真的以同一个字开头：迟到的那个归上一句，自己的这个留下
TEST(CaptionTokenTrack, OnlyOneCharacterIsClaimed)
{
    CaptionTokenTrack track;
    Tokens all;
    feed(track, all, { { 30400, { "都", "很" } } });
    track.cut(1, 32000);
    track.setFinalText(0, "都很好。");
    feed(track, all, { { 68800, { "好", "好", "的" } }, { 78400, { "谢" } } });
    EXPECT_EQ(track.textOf(0), "都很好");
    EXPECT_EQ(track.textOf(1), "好的谢");
}

TEST(CaptionTokenTrack, TimedModelsKeepTheirTimestampsAndIgnoreFinalText)
{
    CaptionTokenTrack track;
    track.update({ " one" }, { 0.5f }, 0, 0, 20000);
    track.cut(1, 24000);
    track.setFinalText(0, "好");
    track.update({ " one", "好" }, { 0.5f, 2.0f }, 0, 20000, 40000);
    EXPECT_EQ(track.textOf(1), "好");
}

TEST(CaptionTokenTrack, RestartedStreamKeepsTheCurrentSentence)
{
    CaptionTokenTrack track;
    track.update({ " before" }, { 0.5f }, 0, 0, 20000);
    track.takeChanges();
    track.newStream();
    // 新流的第一个 token 模型不给前导空格
    const auto words = track.update({ "after" }, { 0.5f }, 20000, 20000, 40000);
    ASSERT_EQ(words.size(), 1);
    EXPECT_TRUE(words[0].wordStart);
    EXPECT_EQ(track.takeChanges(), (Changes{ { 0, "before after" } }));
}

TEST(CaptionTokenTrack, ResetForgetsEverything)
{
    CaptionTokenTrack track;
    track.update({ " old" }, { 0.5f }, 0, 0, 20000);
    track.reset(7);
    track.update({ " new" }, { 0.5f }, 20000, 20000, 40000);
    EXPECT_EQ(track.takeChanges(), (Changes{ { 7, "new" } }));
}

TEST(CaptionTokenTrack, PunctuationIsNotAWordAndSubwordsDoNotStartOne)
{
    CaptionTokenTrack track;
    const auto words = track.update({ " qu", "ar", ",", " ", "ter", " a" }, { 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f }, 0, 0, 16000);
    EXPECT_EQ(starts(words), (QList<bool>{ true, false, true, true }));
    EXPECT_EQ(track.textOf(0), "quar, ter a");
}

TEST(CaptionTokenTrack, BpeUnderlineMarkerBecomesASpace)
{
    CaptionTokenTrack track;
    track.update({ "\xe2\x96\x81HE", "LLO", "\xe2\x96\x81WORLD" }, { 0.1f, 0.2f, 0.3f }, 0, 0, 16000);
    EXPECT_EQ(track.textOf(0), "HELLO WORLD");
}

TEST(CaptionTokenTrack, ParaformerPiecesJoinLikeTheRecognizerText)
{
    CaptionTokenTrack track;
    const auto words = track.update({ "good", "mor@@", "ning", "你", "好", "o@@", "k" }, {}, 0, 0, 16000);
    EXPECT_EQ(track.textOf(0), "good morning 你好 ok");
    EXPECT_EQ(starts(words), (QList<bool>{ true, true, false, true, true, true, false }));
}

TEST(CaptionTokenTrack, OldSentencesAreDroppedWithoutDisturbingTheStream)
{
    CaptionTokenTrack track;
    Tokens tokens;
    Times times;
    for (int i = 0; i < 20; ++i) {
        tokens.push_back(" w" + std::to_string(i));
        times.push_back(float(i) + 0.5f);
        track.update(tokens, times, 0, i * 16000, (i + 1) * 16000);
        track.takeChanges();
        track.cut(i + 1, (i + 1) * 16000);
    }
    EXPECT_EQ(track.textOf(0), "");
    EXPECT_EQ(track.textOf(19), "w19");
    tokens.push_back(" last");
    times.push_back(20.5f);
    const auto words = track.update(tokens, times, 0, 20 * 16000, 21 * 16000);
    ASSERT_EQ(words.size(), 1);
    EXPECT_EQ(track.textOf(20), "last");
}

// 「…整体情况。」音频到 71680 结束，末两个字在那之后的解码里才出来
TEST(CaptionTokenTrack, LastCharactersDecodedAfterTheCutStayInTheirSentence)
{
    CaptionTokenTrack track;
    Tokens all;
    feed(track, all, { { 59200, { "项", "目", "的", "整" } }, { 68800, { "体", "情" } } });
    track.cut(1, 71680);
    feed(track, all, { { 78400, { "况" } }, { 88000, {} }, { 97600, { "目" } }, { 107200, { "前", "一", "共" } } });
    EXPECT_EQ(track.textOf(0), "项目的整体情况");
    EXPECT_EQ(track.textOf(1), "目前一共");
}

namespace {
// 「觉得产品很好用。」→「但是安装…复杂。」→「所以我们决…」：「用」和「杂」都等到下一句开口才吐出来
void feedLateCharacters(CaptionTokenTrack& track, Tokens& all, const QString& first, const QString& second)
{
    feed(track, all, { { 164800, { "觉", "的", "产", "品" } }, { 174400, { "很", "好" } } });
    track.cut(1, 171840);
    if (!first.isEmpty()) track.setFinalText(0, first);
    feed(track, all, { { 184000, {} }, { 212800, { "用", "展", "示", "安" } }, { 222400, { "装", "过", "程" } },
                       { 232000, { "比", "较", "复" } } });
    track.cut(2, 229760);
    if (!second.isEmpty()) track.setFinalText(1, second);
    feed(track, all, { { 241600, {} }, { 251200, { "杂" } }, { 260800, { "所", "以", "我", "们", "决" } } });
}
}

TEST(CaptionTokenTrack, LateLastCharacterIsClaimedByTheFinalText)
{
    CaptionTokenTrack track;
    Tokens all;
    feedLateCharacters(track, all, "大部分人觉得产品很好用。", "但是安装过程比较复杂。");
    EXPECT_EQ(track.textOf(0), "觉的产品很好用");
    EXPECT_EQ(track.textOf(1), "展示安装过程比较复杂");
    EXPECT_EQ(track.textOf(2), "所以我们决");
}

TEST(CaptionTokenTrack, FinalTextArrivingAfterTheCharacterStillClaimsIt)
{
    CaptionTokenTrack track;
    Tokens all;
    feedLateCharacters(track, all, {}, {});
    track.takeChanges();
    EXPECT_EQ(track.textOf(1).front(), QChar(u'用'));
    track.setFinalText(1, "但是安装过程比较复杂。");
    track.setFinalText(0, "大部分人觉得产品很好用。");
    EXPECT_EQ(track.takeChanges(), (Changes{ { 0, "觉的产品很好用" }, { 1, "展示安装过程比较复杂" }, { 2, "所以我们决" } }));
}

TEST(CaptionTokenTrack, HomophoneOfTheFinalCharacterIsClaimed)
{
    CaptionTokenTrack track;
    Tokens all;
    feedLateCharacters(track, all, "很好拥！", {});
    EXPECT_EQ(track.textOf(0), "觉的产品很好用");
}

// 正式结果做过数字规整：「百分之十」写成 10%
TEST(CaptionTokenTrack, LateNumeralIsClaimedWhenTheFinalTextUsesDigits)
{
    for (const auto& [written, spoken] : { std::pair{ "上涨了10%。", "十" }, { "共200", "百" }, { "第5", "五" } }) {
        CaptionTokenTrack track;
        Tokens all;
        feed(track, all, { { 30400, { "上", "涨" } } });
        track.cut(1, 32000);
        track.setFinalText(0, QString::fromUtf8(written));
        feed(track, all, { { 68800, { spoken, "麻", "烦" } } });
        EXPECT_EQ(track.textOf(1), "麻烦") << written;
    }
}

TEST(CaptionTokenTrack, FirstCharacterIsKeptWhenTheOlderSentenceAlreadyHasItsEnd)
{
    CaptionTokenTrack track;
    Tokens all;
    feed(track, all, { { 30400, { "很", "好" } } });
    track.cut(1, 32000);
    track.setFinalText(0, "很好。");
    feed(track, all, { { 68800, { "好", "的" } } });
    EXPECT_EQ(track.textOf(1), "好的");
}

TEST(CaptionTokenTrack, WordsFromLongBeforeTheSentenceAudioAreLeftOut)
{
    CaptionTokenTrack track;
    track.update({ " you", " the", " near", " yes" }, { 2.0f, 10.0f, 20.5f, 21.5f }, 0, 0, 23 * 16000);
    EXPECT_EQ(track.textOf(0), "you the near yes");   // 还没切出时照常显示
    track.cut(1, 23 * 16000, 21 * 16000);
    EXPECT_EQ(track.textOf(0), "near yes");
}

TEST(CaptionTokenTrack, ACutNeverMovesBackwards)
{
    CaptionTokenTrack track;
    track.update({ " one" }, { 1.25f }, 0, 0, 40000);
    track.cut(1, 30000);
    track.cut(2, 10000);
    EXPECT_EQ(track.textOf(0), "one");
    EXPECT_EQ(track.textOf(2), "");
}

TEST(CaptionTokenTrack, ShrunkTokenListDropsTheWithdrawnWords)
{
    CaptionTokenTrack track;
    track.update({ " a", " b", " c" }, { 0.1f, 0.2f, 0.3f }, 0, 0, 16000);
    track.update({ " a" }, { 0.1f }, 0, 16000, 20000);
    EXPECT_EQ(track.textOf(0), "a");
    track.update({ " a", " d" }, { 0.1f, 1.3f }, 0, 20000, 24000);
    EXPECT_EQ(track.textOf(0), "a d");
}
