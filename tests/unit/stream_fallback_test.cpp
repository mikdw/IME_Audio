#include <gtest/gtest.h>

#include "services/StreamFallback.h"
#include "ui/models/LiveCaptionModel.h"

TEST(StreamFallback, GeminiAndFileModeAreExcluded)
{
    EXPECT_TRUE(StreamFallback::allowed(AsrBackendKind::Sherpa, false));
    EXPECT_TRUE(StreamFallback::allowed(AsrBackendKind::Groq, false));
    EXPECT_TRUE(StreamFallback::allowed(AsrBackendKind::Gladia, false));
    EXPECT_FALSE(StreamFallback::allowed(AsrBackendKind::Gemini, false));
    EXPECT_FALSE(StreamFallback::allowed(AsrBackendKind::Sherpa, true));
}

TEST(StreamFallback, PunctuationCountsAsNothing)
{
    EXPECT_FALSE(StreamFallback::hasContent(""));
    EXPECT_FALSE(StreamFallback::hasContent(" . 。,"));
    EXPECT_TRUE(StreamFallback::hasContent("好"));
    EXPECT_TRUE(StreamFallback::hasContent("7."));
}

TEST(StreamFallback, NeedsTwoWordsOrTwoCjkCharacters)
{
    EXPECT_FALSE(StreamFallback::usable(""));
    EXPECT_FALSE(StreamFallback::usable("Yeah."));
    EXPECT_FALSE(StreamFallback::usable("don't"));
    EXPECT_FALSE(StreamFallback::usable("嗯。"));
    EXPECT_TRUE(StreamFallback::usable("thank you"));
    EXPECT_TRUE(StreamFallback::usable("你好"));
}

namespace {
quint64 say(LiveCaptionModel& model, const QString& partial, quint64 id)
{
    model.setSpeaking(true);
    model.setPartial(model.epoch(), partial);
    model.onUtteranceReady(id, 1000);
    return model.epoch() - 1;
}
}

TEST(CaptionStreamText, IsKeptPerUtteranceAfterTheDisplayMovedOn)
{
    LiveCaptionModel model;
    say(model, "first sentence", 1);
    say(model, "second sentence", 2);
    model.setPartial(model.epoch(), "third");
    EXPECT_EQ(model.takeStreamText(1), "first sentence");
    EXPECT_EQ(model.takeStreamText(2), "second sentence");
    EXPECT_EQ(model.takeStreamText(1), "") << "取走后即删除";
}

TEST(CaptionStreamText, FollowsLateAndMovedWords)
{
    LiveCaptionModel model;
    const quint64 first = say(model, "one two three", 1);
    model.setPartial(first, "one two three four");
    const quint64 second = say(model, "five", 2);
    model.setPartial(first, "one two");
    EXPECT_EQ(model.takeStreamText(1), "one two");
    model.setPartial(second, "");   // 切句把字全挪给了下一句
    EXPECT_EQ(model.takeStreamText(2), "");
}

TEST(CaptionStreamText, IgnoresTheDisplayFilterAndNeedsNoSpeakingFlag)
{
    LiveCaptionModel model;
    model.setTextFilter([](const QString&) { return QStringLiteral("filtered"); });
    model.setPartial(model.epoch(), "HELLO THERE");   // VAD 没听到，也就没有「正在说话」
    model.onUtteranceReady(1, 1000);
    EXPECT_EQ(model.takeStreamText(1), "Hello there");
}

TEST(CaptionStreamText, DroppedForMergedUtterancesResultsAndClear)
{
    LiveCaptionModel model;
    say(model, "second half", 1);
    model.discardStreamText(1);
    EXPECT_EQ(model.takeStreamText(1), "");

    say(model, "has a result", 2);
    model.onTranscribed(2, "done", 2000);
    EXPECT_EQ(model.takeStreamText(2), "");

    say(model, "old session", 3);
    model.clear();
    EXPECT_EQ(model.takeStreamText(3), "");
}
