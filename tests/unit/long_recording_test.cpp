#include <gtest/gtest.h>

#include <QStringList>
#include <cmath>
#include <random>
#include <vector>

#include "audio/PauseCut.h"
#include "sherpa/LongRecording.h"

namespace {

constexpr int kRate = 16000;
constexpr DecodeLimit kWhisper{ 29.5, 29.5 };
constexpr DecodeLimit kLlm{ 29.5, 15.0 };
constexpr DecodeLimit kLoose{ 120.0, 120.0 };

int64_t at(double sec) { return static_cast<int64_t>(sec * kRate); }
SampleRange sec(double begin, double end) { return { at(begin), at(end) }; }
double toSec(int64_t samples) { return double(samples) / kRate; }

// 人声段里是响的正弦波，其余是很轻的底噪
std::vector<float> record(double seconds, const std::vector<SampleRange>& speech, float floorAmp = 0.0005f)
{
    std::vector<float> out(static_cast<size_t>(at(seconds)));
    for (size_t i = 0; i < out.size(); ++i) out[i] = (i % 2 ? floorAmp : -floorAmp);
    for (const SampleRange& s : speech)
        for (int64_t i = s.begin; i < std::min<int64_t>(s.end, int64_t(out.size())); ++i)
            out[size_t(i)] = 0.3f * std::sin(0.17f * float(i));
    return out;
}

// 整段都响，只在给定的几处按给定幅度轻下去
std::vector<float> loudWithDips(double seconds, const std::vector<std::pair<SampleRange, float>>& dips)
{
    auto out = record(seconds, { sec(0, seconds) });
    for (const auto& [range, gain] : dips)
        for (int64_t i = range.begin; i < range.end; ++i) out[size_t(i)] *= gain;
    return out;
}

double quietAt(const std::vector<float>& samples)
{
    return toSec(int64_t(PauseCut::quietestPoint(samples.data(), samples.size(), 0, kRate)));
}

std::vector<LongRecording::Piece> split(double seconds, const std::vector<SampleRange>& speech,
                                        const DecodeLimit& limit = kWhisper)
{
    return LongRecording::split(record(seconds, speech), kRate, speech, limit);
}

// 不论怎么切：首尾相接、不重不漏、每段都在上限之内，也不切碎
void expectCoversWithinLimit(const std::vector<LongRecording::Piece>& pieces, double seconds, const DecodeLimit& limit)
{
    ASSERT_FALSE(pieces.empty());
    EXPECT_EQ(pieces.front().range.begin, 0);
    EXPECT_EQ(pieces.back().range.end, at(seconds));
    for (size_t i = 0; i < pieces.size(); ++i) {
        EXPECT_GT(pieces[i].range.size(), 0);
        EXPECT_LE(pieces[i].range.size(), at(limit.pieceSec));
        if (i > 0) EXPECT_EQ(pieces[i].range.begin, pieces[i - 1].range.end);
        if (i + 1 < pieces.size()) EXPECT_GE(toSec(pieces[i].range.size()), std::min(limit.pieceSec / 2, 10.0) - 0.51);
    }
    if (pieces.size() < 2) return;
    EXPECT_GE(toSec(pieces.back().range.size()), std::min(limit.pieceSec / 2, 10.0) / 5 - 0.01);
    // 剩下的装得进一段就不再切
    EXPECT_GT(pieces.back().range.end - pieces[pieces.size() - 2].range.begin, at(limit.pieceSec));
}

LongRecording::Piece piece(double begin, double end, int pauseMs = 500, bool hasSpeech = true)
{
    return { sec(begin, end), pauseMs, hasSpeech };
}

// 记下识别了哪几段，按顺序给出预先写好的文字
struct FakeRecognizer {
    QStringList texts;
    std::vector<SampleRange> asked;
    int failAt = -1;
    int cancelAfter = -1;
    bool faint = false;

    LongRecording::Steps steps()
    {
        return { [this](const SampleRange& range, QString* text) {
                    asked.push_back(range);
                    if (int(asked.size()) - 1 == failAt) return false;
                    *text = texts.value(int(asked.size()) - 1);
                    return true;
                },
                 [this](const SampleRange&) { return faint; },
                 [this]() { return cancelAfter >= 0 && int(asked.size()) >= cancelAfter; } };
    }
};

}

TEST(PauseCutTest, PicksTheLongestPauseInRange)
{
    // 停顿：2~2.2、5~5.6、8~8.3
    const std::vector<SampleRange> speech{ sec(0, 2), sec(2.2, 5), sec(5.6, 8), sec(8.3, 10) };
    const auto best = PauseCut::longestPause(speech, 0, size_t(at(10)));
    ASSERT_TRUE(best);
    EXPECT_NEAR(toSec(best->middle()), 5.3, 0.01);

    const auto later = PauseCut::longestPause(speech, size_t(at(6)), size_t(at(10)));
    ASSERT_TRUE(later);
    EXPECT_NEAR(toSec(later->middle()), 8.15, 0.01);
}

TEST(PauseCutTest, PrefersTheLaterOfEqualPauses)
{
    const std::vector<SampleRange> speech{ sec(0, 2), sec(2.5, 7), sec(7.5, 10) };
    const auto best = PauseCut::longestPause(speech, 0, size_t(at(10)));
    ASSERT_TRUE(best);
    EXPECT_NEAR(toSec(best->middle()), 7.25, 0.01);
}

TEST(PauseCutTest, NoPauseWhenSpeechIsUnbroken)
{
    EXPECT_FALSE(PauseCut::longestPause({ sec(0, 10) }, 0, size_t(at(10))));
    EXPECT_FALSE(PauseCut::longestPause({}, 0, size_t(at(10))));
    // 人声段首尾相接或重叠，中间没有停顿
    EXPECT_FALSE(PauseCut::longestPause({ sec(0, 5), sec(5, 10) }, 0, size_t(at(10))));
    EXPECT_FALSE(PauseCut::longestPause({ sec(0, 6), sec(5, 10) }, 0, size_t(at(10))));
}

TEST(PauseCutTest, QuietestPointLandsInTheDip)
{
    const auto samples = record(10, { sec(0, 6), sec(6.4, 10) });
    const size_t cut = PauseCut::quietestPoint(samples.data(), samples.size(), size_t(at(3)), kRate);
    EXPECT_GT(toSec(int64_t(cut)), 6.0);
    EXPECT_LT(toSec(int64_t(cut)), 6.4);
    // 范围不足一个 200 ms 窗：没得挑
    EXPECT_EQ(PauseCut::quietestPoint(samples.data(), samples.size(), samples.size() - 100, kRate), samples.size());
}

TEST(PauseCutTest, QuietestPointIgnoresGapsBetweenWords)
{
    // 3 秒处 60 ms 的字间空隙很静，7 秒处 0.3 秒的停顿没那么静
    EXPECT_NEAR(quietAt(loudWithDips(10, { { sec(3, 3.06), 0.001f }, { sec(7, 7.3), 0.03f } })), 7.15, 0.08);
}

TEST(PauseCutTest, QuietestPointPrefersLaterButNotOverARealPause)
{
    EXPECT_GT(quietAt(loudWithDips(10, {})), 9.8);                                    // 一样响：取最后
    EXPECT_NEAR(quietAt(loudWithDips(10, { { sec(1, 1.3), 0.1f } })), 1.15, 0.08);    // 轻 20 dB 的停顿在最前面也要选它
    EXPECT_NEAR(quietAt(loudWithDips(10, { { sec(2, 2.2), 0.01f } })), 2.1, 0.015);   // 落在停顿正中，不是边上
    // 两处都很轻，也要分得出哪处更轻
    EXPECT_NEAR(quietAt(loudWithDips(10, { { sec(3, 3.2), 0.0001f }, { sec(6, 6.2), 0.01f } })), 3.1, 0.015);
}

TEST(PauseCutTest, SearchRangeIsAtMostHalfTheLimit)
{
    EXPECT_EQ(PauseCut::searchSamples(at(29.5), kRate), at(10));
    EXPECT_EQ(PauseCut::searchSamples(at(3), kRate), at(1.5));
}

TEST(LongRecordingTest, StaysWholeUpToTheLimit)
{
    for (const DecodeLimit& limit : { kWhisper, kLlm }) {
        const auto pieces = split(29.5, { sec(0, 14), sec(15, 29.5) }, limit);
        ASSERT_EQ(pieces.size(), 1u);
        EXPECT_EQ(pieces[0].range.size(), at(29.5));
        EXPECT_EQ(pieces[0].pauseMs, -1);
    }
}

TEST(LongRecordingTest, ModelsWithoutALimitAreNeverSplit)
{
    EXPECT_EQ(split(300, { sec(0, 300) }, DecodeLimit{}).size(), 1u);
}

TEST(LongRecordingTest, CutsInTheMiddleOfPauses)
{
    std::vector<SampleRange> speech;
    for (double t = 0; t < 400; t += 4) speech.push_back(sec(t, t + 3.6));   // 每 4 秒停 0.4 秒
    const auto samples = record(400, speech);
    for (const DecodeLimit& limit : { kWhisper, kLlm, kLoose }) {
        const auto pieces = LongRecording::split(samples, kRate, speech, limit);
        expectCoversWithinLimit(pieces, 400, limit);
        EXPECT_GE(pieces.size(), 4u);
        for (size_t i = 1; i < pieces.size(); ++i) {
            // 正中，不贴着前后的人声：VAD 报的边界本身就有误差
            EXPECT_NEAR(std::fmod(toSec(pieces[i].range.begin), 4.0), 3.8, 0.01);
            EXPECT_NEAR(pieces[i].pauseMs, 400, 5);
        }
    }
}

TEST(LongRecordingTest, FallsBackToTheQuietestSpotWithoutPauses)
{
    // VAD 觉得一直在说（speech 只有一段），声音在 26 秒处轻了 0.3 秒
    const auto samples = record(50, { sec(0, 26), sec(26.3, 50) });
    for (const std::vector<SampleRange>& speech : { std::vector<SampleRange>{ sec(0, 50) }, std::vector<SampleRange>{} }) {
        const auto pieces = LongRecording::split(samples, kRate, speech, kWhisper);
        ASSERT_EQ(pieces.size(), 2u);
        EXPECT_GT(toSec(pieces[0].range.end), 26.0);
        EXPECT_LT(toSec(pieces[0].range.end), 26.3);
        EXPECT_EQ(pieces[1].pauseMs, 0);
        // VAD 一点人声都没听到时照实报告，由更灵敏的检测决定要不要识别：整段都是噪声时 Whisper 会逐段编出字来
        for (const auto& piece : pieces) EXPECT_EQ(piece.hasSpeech, !speech.empty());
    }
}

// 停顿跨过搜索范围的边：只露出一截也算停顿，不能改去切别处
TEST(LongRecordingTest, PauseStickingOutOfTheSearchRangeStillCounts)
{
    // 停顿 18.9~20.3 里有噪声，27 秒处的话说得轻
    const auto lead = loudWithDips(45, { { sec(27, 27.3), 0.01f } });
    auto pieces = LongRecording::split(lead, kRate, { sec(0, 18.9), sec(20.3, 45) }, kWhisper);
    EXPECT_NEAR(toSec(pieces[0].range.end), 19.9, 0.01);
    const auto tail = loudWithDips(45, { { sec(22, 22.3), 0.01f } });
    pieces = LongRecording::split(tail, kRate, { sec(0, 28.7), sec(30.5, 45) }, kWhisper);
    EXPECT_NEAR(toSec(pieces[0].range.end), 29.1, 0.01);
}

// 刚超过上限时，不能只剩零点几秒单独送识别
TEST(LongRecordingTest, LastPieceIsNeverASliver)
{
    for (double total = 29.6; total < 62; total += 0.37) {
        std::vector<SampleRange> speech;
        for (const SampleRange& s : { sec(0, 29.2), sec(29.45, 58.4), sec(58.9, 62) })
            if (s.begin < at(total)) speech.push_back({ s.begin, std::min(s.end, at(total)) });
        const auto pieces = split(total, speech);
        expectCoversWithinLimit(pieces, total, kWhisper);
        EXPECT_GE(toSec(pieces.back().range.size()), 1.99) << "total " << total;
    }
}

// 说完一段停下来想了很久：停顿比找切点的范围还长，也要切在停顿里，并报出完整的停顿时长
TEST(LongRecordingTest, HandlesAPauseLongerThanTheSearchRange)
{
    const std::vector<SampleRange> speech{ sec(0, 12), sec(75, 90) };
    const auto pieces = split(90, speech);
    expectCoversWithinLimit(pieces, 90, kWhisper);
    ASSERT_GE(pieces.size(), 3u);
    for (size_t i = 0; i < pieces.size(); ++i) {
        EXPECT_EQ(pieces[i].hasSpeech, i == 0 || i + 1 == pieces.size());
        if (i == 0) continue;
        EXPECT_GE(pieces[i].range.begin, at(12));
        EXPECT_LE(pieces[i].range.begin, at(75));
        EXPECT_NEAR(pieces[i].pauseMs, 63000, 5);
    }
    // 最后一段从开口前半秒开始：不带着一长串静音，也不丢开头的字
    EXPECT_NEAR(toSec(pieces.back().range.begin), 74.5, 0.01);

    // 静音比搜索范围长、但不到一整段时一样
    EXPECT_NEAR(toSec(split(68, { sec(0, 28), sec(42, 68) }).back().range.begin), 41.5, 0.01);
}

// VAD 说后面半分钟都没人说话，其实是话被噪声盖住了：切在其中轻的地方，不能不看音量直接切
TEST(LongRecordingTest, MaskedSpeechIsCutAtItsQuietestSpot)
{
    std::vector<std::pair<SampleRange, float>> dips{ { sec(0.5, 0.7), 0.0001f } };   // 更轻，但在搜索范围之外
    for (double t = 3; t < 90; t += 3) dips.push_back({ sec(t, t + 0.3), 0.01f });
    const auto pieces = LongRecording::split(loudWithDips(90, dips), kRate, { sec(80, 90) }, kWhisper);
    expectCoversWithinLimit(pieces, 90, kWhisper);
    ASSERT_GE(pieces.size(), 4u);
    for (size_t i = 1; i <= 2; ++i) EXPECT_NEAR(std::fmod(toSec(pieces[i].range.begin), 3.0), 0.15, 0.12);
}

// VAD 说有 6 秒没人说话，其实是话被噪声盖住了：不能切在正中，要挑其中最轻的地方
TEST(LongRecordingTest, LongPauseIsCutAtItsQuietestSpot)
{
    // 28.5 秒处更轻，但在那段「停顿」之外，不能切过去
    const auto samples = loudWithDips(45, { { sec(26.8, 27.1), 0.01f }, { sec(28.5, 28.8), 0.0001f } });
    const auto pieces = LongRecording::split(samples, kRate, { sec(0, 21), sec(27.5, 45) }, kWhisper);
    ASSERT_EQ(pieces.size(), 2u);
    EXPECT_GT(toSec(pieces[0].range.end), 26.8);
    EXPECT_LT(toSec(pieces[0].range.end), 27.1);
}

TEST(LongRecordingTest, RandomRecordingsAreFullyCovered)
{
    std::mt19937 rng(20261225);
    std::uniform_real_distribution<double> speechLen(0.2, 25.0), pauseLen(0.16, 12.0), length(1.0, 200.0);
    for (int round = 0; round < 60; ++round) {
        const double total = std::floor(length(rng) * (round % 6 ? 1 : 4) * 100) / 100;
        std::vector<SampleRange> speech;
        for (double t = pauseLen(rng); t < total;) {
            const double end = std::min(total, t + speechLen(rng));
            speech.push_back(sec(t, end));
            t = end + pauseLen(rng);
        }
        const std::vector<float> samples(size_t(at(total)), 0.0f);
        for (const DecodeLimit& limit : { kWhisper, kLlm, kLoose }) {
            const auto pieces = LongRecording::split(samples, kRate, speech, limit);
            if (total <= limit.maxSec) EXPECT_EQ(pieces.size(), 1u);
            else expectCoversWithinLimit(pieces, total, limit);
        }
    }
}

TEST(LongRecordingTest, JoinsPiecesInOrderIntoOneText)
{
    const std::vector<LongRecording::Piece> pieces{ piece(0, 28, -1), piece(28, 55), piece(55, 70) };
    FakeRecognizer en{ { "First part.", "Second part.", "Third part." } };
    QString text;
    ASSERT_EQ(LongRecording::recognize(pieces, en.steps(), &text), LongRecording::Outcome::Done);
    EXPECT_EQ(text, QStringLiteral("First part. Second part. Third part."));
    ASSERT_EQ(en.asked.size(), 3u);
    for (size_t i = 0; i < pieces.size(); ++i) EXPECT_EQ(en.asked[i].begin, pieces[i].range.begin);

    // 中文段尾的句号按停顿长短处理，与连续听写一致；最后一段的句号要留住
    FakeRecognizer zh{ { QStringLiteral("跨过那条河。"), QStringLiteral("第四件事。"), QStringLiteral("第五件事。") } };
    ASSERT_EQ(LongRecording::recognize({ piece(0, 28, -1), piece(28, 55, 300), piece(55, 70, 3000) }, zh.steps(), &text),
              LongRecording::Outcome::Done);
    EXPECT_EQ(text, QStringLiteral("跨过那条河，第四件事。第五件事。"));
}

// 中途停很久也是同一次听写，两段之间照样要隔开
TEST(LongRecordingTest, VeryLongPauseStillSeparatesText)
{
    FakeRecognizer en{ { "Before.", "After." } };
    QString text;
    LongRecording::recognize({ piece(0, 28, -1), piece(28, 55, 60000) }, en.steps(), &text);
    EXPECT_EQ(text, QStringLiteral("Before. After."));

    FakeRecognizer zh{ { QStringLiteral("前面。"), QStringLiteral("后面。") } };
    LongRecording::recognize({ piece(0, 28, -1), piece(28, 55, 60000) }, zh.steps(), &text);
    EXPECT_EQ(text, QStringLiteral("前面。后面。"));
}

TEST(LongRecordingTest, SkipsPiecesWithoutSpeechUnlessFaintlyHeard)
{
    const std::vector<LongRecording::Piece> pieces{ piece(0, 28, -1), piece(28, 56, 30000, false), piece(56, 70, 30000) };
    FakeRecognizer quiet{ { "One.", "Two." } };
    QString text;
    ASSERT_EQ(LongRecording::recognize(pieces, quiet.steps(), &text), LongRecording::Outcome::Done);
    EXPECT_EQ(quiet.asked.size(), 2u);
    EXPECT_EQ(text, QStringLiteral("One. Two."));

    FakeRecognizer noisy{ { "One.", "Masked.", "Two." } };
    noisy.faint = true;
    ASSERT_EQ(LongRecording::recognize(pieces, noisy.steps(), &text), LongRecording::Outcome::Done);
    EXPECT_EQ(text, QStringLiteral("One. Masked. Two."));
}

// 有一段识别失败就整次报错，不能交出少了一截的文字
TEST(LongRecordingTest, OneFailedPieceFailsTheWhole)
{
    FakeRecognizer fake{ { "One.", "Two.", "Three." } };
    fake.failAt = 1;
    QString text = QStringLiteral("untouched");
    EXPECT_EQ(LongRecording::recognize({ piece(0, 28, -1), piece(28, 55), piece(55, 70) }, fake.steps(), &text),
              LongRecording::Outcome::Failed);
    EXPECT_EQ(fake.asked.size(), 2u);
    EXPECT_EQ(text, QStringLiteral("untouched"));
}

// 叫停时检测只听了一半，不能把没听完的那段当成没人说话、交出少一截的文字
TEST(LongRecordingTest, CancelledWhileListeningIsNotSilence)
{
    FakeRecognizer fake{ { "One." } };
    fake.cancelAfter = 1;
    QString text = QStringLiteral("untouched");
    EXPECT_EQ(LongRecording::recognize({ piece(0, 28, -1), piece(28, 50, 500, false) }, fake.steps(), &text),
              LongRecording::Outcome::Cancelled);
    EXPECT_EQ(text, QStringLiteral("untouched"));
}

TEST(LongRecordingTest, StopsBetweenPiecesWhenCancelled)
{
    FakeRecognizer fake{ { "One.", "Two.", "Three." } };
    fake.cancelAfter = 1;
    QString text = QStringLiteral("untouched");
    EXPECT_EQ(LongRecording::recognize({ piece(0, 28, -1), piece(28, 55), piece(55, 70) }, fake.steps(), &text),
              LongRecording::Outcome::Cancelled);
    EXPECT_EQ(fake.asked.size(), 1u);
    EXPECT_EQ(text, QStringLiteral("untouched"));
}
