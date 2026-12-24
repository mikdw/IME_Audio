#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "sherpa/CaptionTokenTrack.h"

namespace {

using Tokens = std::vector<std::string>;
using Times = std::vector<float>;
using Changes = QList<std::pair<quint64, QString>>;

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
    const auto words = track.update({ "你", "好" }, {}, 0, 1000, 3000);
    ASSERT_EQ(words.size(), 2);
    EXPECT_EQ(words[0].pos, 2000);
    EXPECT_EQ(words[1].pos, 3000);
    const auto more = track.update({ "你", "好", "吗" }, {}, 0, 3000, 9000);
    ASSERT_EQ(more.size(), 1);
    EXPECT_EQ(more[0].pos, 9000);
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
