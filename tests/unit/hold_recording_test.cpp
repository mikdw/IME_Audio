#include <gtest/gtest.h>

#include "audio/HoldRecording.h"

// 自动监听开着时按住说话：松开时送整段、送断句器剩下的，还是什么都不送

namespace {

using Release = HoldRecording::Release;

Release releaseOf(const HoldRecording& hold, bool hasPieces, bool speech)
{
    return hold.release(hasPieces, [speech](const QByteArray&) { return speech; });
}

HoldRecording held(const QByteArray& audio, qsizetype limit = 100)
{
    HoldRecording hold;
    hold.begin(limit);
    hold.append(audio);
    return hold;
}

}

TEST(HoldRecording, ShortSpeechTheSegmenterMissedIsSentWhole)
{
    const HoldRecording hold = held("speech");
    EXPECT_EQ(releaseOf(hold, false, true), Release::Whole);
    EXPECT_EQ(hold.audio(), "speech");
}

TEST(HoldRecording, NothingIsSentWhenNobodySpoke)
{
    EXPECT_EQ(releaseOf(held("noise"), false, false), Release::Nothing);
    EXPECT_EQ(releaseOf(held({}), false, true), Release::Nothing);
}

TEST(HoldRecording, TheSpeechCheckHearsTheWholeRecording)
{
    HoldRecording hold = held("one ");
    hold.append("two");
    QByteArray heard;
    hold.release(false, [&heard](const QByteArray& pcm) { heard = pcm; return true; });
    EXPECT_EQ(heard, "one two");
}

TEST(HoldRecording, TheWholeRecordingBeatsAnUnfinishedPiece)
{
    EXPECT_EQ(releaseOf(held("speech"), true, false), Release::Whole);
}

TEST(HoldRecording, OverTheLimitThePiecesAreSentBecauseTheyStillHaveTheBeginning)
{
    HoldRecording hold = held("0123456789", 10);
    EXPECT_EQ(releaseOf(hold, true, true), Release::Whole);
    hold.append("ab");
    EXPECT_EQ(hold.audio(), "23456789ab");
    EXPECT_EQ(releaseOf(hold, true, true), Release::Pieces);
    EXPECT_EQ(releaseOf(hold, false, true), Release::Whole);
}

TEST(HoldRecording, OtherRecordingsAreLeftToTheSegmenter)
{
    HoldRecording hold;
    hold.append("dictation");
    EXPECT_TRUE(hold.audio().isEmpty());
    EXPECT_EQ(releaseOf(hold, false, true), Release::Pieces);

    hold = held("first sentence");
    hold.reset();   // 交出过一句，或下一次开录
    hold.append("rest");
    EXPECT_FALSE(hold.active());
    EXPECT_TRUE(hold.audio().isEmpty());
    EXPECT_EQ(releaseOf(hold, true, true), Release::Pieces);

    hold = held("0123456789ab", 10);
    hold.begin(10);
    hold.append("new");
    EXPECT_EQ(hold.audio(), "new");
    EXPECT_EQ(releaseOf(hold, true, true), Release::Whole);
}
