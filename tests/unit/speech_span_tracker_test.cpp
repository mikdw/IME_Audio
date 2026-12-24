#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "audio/SpeechSpanTracker.h"

namespace {

using Span = SpeechSpanTracker::Span;
constexpr int64_t kRate = 16000;
constexpr int64_t ms(int64_t v) { return v * kRate / 1000; }

// 按断句器的用法驱动：每块音频 → VAD 段 → 流式进度 → 结算
struct Driver {
    SpeechSpanTracker tracker{ SpeechSpanTracker::Settings{} };
    std::vector<Span> spans;    // 交出的全部音频
    std::vector<Span> led;      // 其中文字主导交出的
    std::vector<Span> vad;      // VAD 报出的段（补边后）
    int64_t now = 0;
    int64_t emittedEnd = 0;
    int extended = 0;
    int cuts = 0;
    bool pending = false;

    void add(const Span& s, bool textLed)
    {
        spans.push_back(s);
        if (textLed) led.push_back(s);
        emittedEnd = s.end;
        // 要交出的音频必须还在断句器的历史里
        EXPECT_GE(s.begin, now - ms(20000 + SpeechSpanTracker::kHistoryMarginMs));
    }

    void settle()
    {
        if (!pending) return;
        pending = false;
        tracker.applyWords();
        if (const auto done = tracker.takeFinishedSpan()) {
            add(*done, true);
        } else if (const auto range = tracker.overLimit()) {
            ++cuts;
            add(tracker.cutAt(range->end - tracker.cutSearchSamples() / 2), true);
        }
    }

    void chunk(int64_t end, bool speaking)
    {
        settle();
        now = end;
        tracker.onAudio(end, speaking);
        pending = true;
    }

    void segment(int64_t begin, int64_t end)
    {
        const Span padded{ std::max(begin - ms(300), emittedEnd), std::min(end + ms(200), now) };
        vad.push_back(padded);
        const auto verdict = tracker.onVadSegment(begin, end);
        if (verdict.absorbed) return;
        Span out = padded;
        if (verdict.extendFrom >= 0 && verdict.extendFrom < out.begin) {
            out.begin = verdict.extendFrom;
            ++extended;
        }
        tracker.onEmitted(out.end, false);
        add(out, false);
    }

    void stop()
    {
        settle();
        if (const auto rest = tracker.finish()) add(*rest, true);
    }

    // ---- 合成场景用：以 100 ms 一块推进到 untilMs，流式进度紧跟 ----
    void run(int untilMs, bool speaking = false, bool decoding = true)
    {
        while (now < ms(untilMs)) {
            chunk(now + ms(100), speaking);
            if (decoding) tracker.onFront(now - ms(200));
        }
        settle();
    }
    void word(int atMs, bool start = true)
    {
        tracker.onWord({ ms(atMs), start });
        pending = true;
        settle();
    }
};

Driver replay(const std::string& name)
{
    Driver d;
    std::ifstream file(std::string(IME_AUDIO_TEST_DATA_DIR) + "/segmentation/" + name);
    EXPECT_TRUE(file.good()) << name;
    std::string line;
    while (std::getline(file, line)) {
        std::istringstream in(line);
        std::string kind;
        int64_t a = 0, b = 0;
        in >> kind >> a >> b;
        if (kind == "c") d.chunk(a, b != 0);
        else if (kind == "s") d.segment(a, b);
        else if (kind == "w") d.tracker.onWord({ a, b != 0 });
        else if (kind == "f") d.tracker.onFront(a);
    }
    d.stop();
    return d;
}

int64_t covered(const std::vector<Span>& of, const std::vector<Span>& by)
{
    int64_t total = 0;
    for (const Span& a : of)
        for (const Span& b : by)
            total += std::max<int64_t>(0, std::min(a.end, b.end) - std::max(a.begin, b.begin));
    return total;
}

int64_t length(const std::vector<Span>& spans)
{
    int64_t total = 0;
    for (const Span& s : spans) total += s.end - s.begin;
    return total;
}

void expectOrdered(const std::vector<Span>& spans)
{
    for (size_t i = 0; i < spans.size(); ++i) {
        EXPECT_LT(spans[i].begin, spans[i].end);
        if (i > 0) {
            EXPECT_GE(spans[i].begin, spans[i - 1].end);
        }
    }
}

}

TEST(SpeechSpanReplay, CleanSpeechIsCutExactlyByTheVad)
{
    const Driver d = replay("pause_clean.txt");
    ASSERT_EQ(d.vad.size(), 17u);
    EXPECT_EQ(d.spans.size(), 17u);
    EXPECT_TRUE(d.led.empty());
    EXPECT_EQ(d.extended, 0);
}

TEST(SpeechSpanReplay, MusicAloneCreatesNoSentences)
{
    const Driver d = replay("music_only.txt");
    EXPECT_TRUE(d.spans.empty());
}

TEST(SpeechSpanReplay, NoisySpeechTheVadMissesIsKept)
{
    const Driver clean = replay("pause_clean.txt");
    const Driver noisy = replay("pause_noisy.txt");
    const double speech = double(length(clean.vad));
    ASSERT_GT(speech, 0);
    EXPECT_LT(covered(clean.vad, noisy.vad) / speech, 0.30);
    EXPECT_GE(covered(clean.vad, noisy.spans) / speech, 0.80);
    expectOrdered(noisy.spans);
}

TEST(SpeechSpanTracker, SingleNoiseWordDoesNotOpenASpan)
{
    Driver d;
    d.run(3000);
    d.word(2500);
    d.run(8000);
    d.word(7500);   // 与上一个相隔超过 3 秒，仍然各是各的
    d.run(12000);
    d.stop();
    EXPECT_FALSE(d.tracker.textLed());
    EXPECT_TRUE(d.spans.empty());
}

TEST(SpeechSpanTracker, SubwordPiecesAreNotCountedAsWords)
{
    Driver d;
    d.run(3000);
    d.word(2500);
    d.word(2700, false);
    EXPECT_FALSE(d.tracker.textLed());
}

TEST(SpeechSpanTracker, TwoUncoveredWordsOpenASpanThatEndsAfterSilence)
{
    Driver d;
    d.run(10000);
    d.word(9000);
    d.word(9500);
    ASSERT_TRUE(d.tracker.textLed());
    d.run(10400);
    EXPECT_TRUE(d.spans.empty()) << "文字只确定到 10.2 秒，离最后一个词还不够 800 ms";
    d.run(12000);
    ASSERT_EQ(d.spans.size(), 1u);
    EXPECT_EQ(d.spans[0].begin, ms(9000 - 1500));
    EXPECT_EQ(d.spans[0].end, ms(9500 + 500));
}

TEST(SpeechSpanTracker, SpanStartsAtPreviousSentenceWhenItIsClose)
{
    Driver d;
    d.run(3000);
    d.tracker.onEmitted(ms(2000), false);
    d.word(5000);
    d.word(5500);
    d.run(9000);
    ASSERT_EQ(d.spans.size(), 1u);
    EXPECT_EQ(d.spans[0].begin, ms(2000));
}

TEST(SpeechSpanTracker, WordsInsideVadSpeechAreCovered)
{
    Driver d;
    d.run(1000);
    d.run(5000, true);
    d.word(2000);
    d.word(3000);
    EXPECT_FALSE(d.tracker.textLed());
    d.segment(ms(1000), ms(4500));
    d.word(4900);   // 段尾 600 ms 之内
    d.word(5000);
    EXPECT_FALSE(d.tracker.textLed());
}

TEST(SpeechSpanTracker, WordsAheadOfTheAudioWaitForTheVad)
{
    Driver d;
    d.run(1000);
    // 流式线程跑在前面：这两个词对应的音频 VAD 还没看到，不能判成漏听
    d.tracker.onWord({ ms(2000), true });
    d.tracker.onWord({ ms(2300), true });
    d.tracker.applyWords();
    EXPECT_FALSE(d.tracker.textLed());
    d.run(3000, true);
    EXPECT_FALSE(d.tracker.textLed());
}

TEST(SpeechSpanTracker, SingleMissedWordExtendsTheNextSegmentBack)
{
    Driver d;
    d.run(10000);
    d.word(8000);
    d.run(12000, true);
    d.segment(ms(9800), ms(11500));
    ASSERT_EQ(d.spans.size(), 1u);
    EXPECT_EQ(d.extended, 1);
    EXPECT_EQ(d.spans[0].begin, ms(8000 - 1500));
}

TEST(SpeechSpanTracker, OldMissedWordDoesNotExtendASegment)
{
    Driver d;
    d.run(3000);
    d.word(2000);
    d.run(20000);
    d.run(22000, true);
    d.segment(ms(20000), ms(21500));
    EXPECT_EQ(d.extended, 0);
}

TEST(SpeechSpanTracker, StalledEngineDoesNotHoldTheSentence)
{
    Driver d;
    d.run(10000);
    d.word(9000);
    d.word(9500);
    // 引擎从此不再前进
    d.run(13000, false, false);
    EXPECT_TRUE(d.spans.empty());
    d.run(15000, false, false);
    ASSERT_EQ(d.spans.size(), 1u);
    EXPECT_EQ(d.spans[0].end, ms(10000));
}

TEST(SpeechSpanTracker, StopWhileTextLedEmitsUpToNow)
{
    Driver d;
    d.run(10000);
    d.word(9000);
    d.word(9500);
    d.stop();
    ASSERT_EQ(d.spans.size(), 1u);
    EXPECT_EQ(d.spans[0].end, ms(10000));
}

TEST(SpeechSpanTracker, StopEmitsARecentPendingWordButNotAnOldOne)
{
    Driver recent;
    recent.run(10000);
    recent.word(9000);
    recent.stop();
    ASSERT_EQ(recent.spans.size(), 1u);
    EXPECT_EQ(recent.spans[0].end, ms(10000));

    Driver old;
    old.run(10000);
    old.word(2000);
    old.stop();
    EXPECT_TRUE(old.spans.empty());
}

TEST(SpeechSpanTracker, SpanOverTheLimitIsCutAndContinues)
{
    Driver d;
    d.run(1000);
    for (int t = 1000; t < 30000; t += 500) {
        d.run(t + 300);
        d.word(t);
    }
    EXPECT_GE(d.cuts, 1);
    EXPECT_TRUE(d.tracker.textLed());
    d.stop();
    expectOrdered(d.spans);
    ASSERT_GE(d.spans.size(), 2u);
    EXPECT_EQ(d.spans[1].begin, d.spans[0].end);
    for (const Span& s : d.spans) EXPECT_LE(s.end - s.begin, ms(20000));
}

TEST(SpeechSpanTracker, AfterAMissTheNextVadOnsetIsTextLedUntilTheVadExplainsEverything)
{
    Driver d;
    d.run(10000);
    d.word(9000);
    d.word(9500);
    d.run(13000);
    ASSERT_EQ(d.spans.size(), 1u);

    d.run(20000, true);              // 漏听过：VAD 一开口就转入文字主导
    EXPECT_TRUE(d.tracker.textLed());
    d.segment(ms(13100), ms(19000));
    EXPECT_EQ(d.spans.size(), 1u) << "文字主导中的 VAD 段只合并";
    d.run(21000);
    ASSERT_EQ(d.spans.size(), 2u);

    d.run(25000, true);              // 上一段全被 VAD 解释了：恢复常态
    EXPECT_FALSE(d.tracker.textLed());
}

TEST(SpeechSpanTracker, WithoutAMissVadOnsetStaysNormal)
{
    Driver d;
    d.run(5000, true);
    d.segment(ms(100), ms(4000));
    d.run(6000);
    d.run(8000, true);
    EXPECT_FALSE(d.tracker.textLed());
}

TEST(SpeechSpanTracker, ResetDropsEverythingFromTheEarlierSession)
{
    Driver d;
    d.run(10000);
    d.word(9000);
    d.tracker.reset(ms(10000));
    d.word(9500);      // 上一会话迟到的词
    d.word(9800);
    EXPECT_FALSE(d.tracker.textLed());
    EXPECT_FALSE(d.tracker.finish());
}

// 切段残留还没交出：词隔得再远，也只能从切点接起
TEST(SpeechSpanTracker, CarriedLeftoverMakesTheTextLedSpanStartAtTheCut)
{
    Driver d;
    d.run(3000);
    d.tracker.onEmitted(ms(2000), true);
    d.run(10000);
    d.word(9000);
    d.word(9500);
    d.stop();
    ASSERT_EQ(d.spans.size(), 1u);
    EXPECT_EQ(d.spans[0].begin, ms(2000));
}

TEST(SpeechSpanTracker, CarriedLeftoverIsNotExtendedBackwards)
{
    Driver d;
    d.run(10000);
    d.tracker.onEmitted(ms(5000), true);
    d.word(8000);
    d.run(12000, true);
    d.segment(ms(9800), ms(11500));
    EXPECT_EQ(d.extended, 0);
}

TEST(SpeechSpanTracker, AbsorbedSegmentPullsTheStartBack)
{
    Driver d;
    d.run(10000);
    d.word(9000);
    d.word(9500);
    ASSERT_TRUE(d.tracker.textLed());
    d.run(11000, true);
    d.segment(ms(6000), ms(10800));
    d.stop();
    ASSERT_EQ(d.spans.size(), 1u);
    EXPECT_EQ(d.spans[0].begin, ms(6000 - 300));
}

TEST(SpeechSpanTracker, WordsJustAfterTheSegmentAreCoveredAndLaterOnesAreNot)
{
    Driver d;
    d.run(1000);
    d.run(4700, true);
    d.segment(ms(1000), ms(4500));
    d.run(5800);
    d.word(5000);   // 段尾 600 ms 之内
    d.word(5050);
    EXPECT_FALSE(d.tracker.textLed());
    d.word(5500);
    d.word(5700);
    EXPECT_TRUE(d.tracker.textLed());
}

TEST(SpeechSpanTracker, MissedWordBeforeAnEmittedSentenceIsForgotten)
{
    Driver d;
    d.run(3000);
    d.word(2000);
    d.tracker.onEmitted(ms(3000), false);
    d.run(5000);
    d.word(4500);
    EXPECT_FALSE(d.tracker.textLed());
}

TEST(SpeechSpanTracker, StalledEngineDoesNotMakeTheNextOnsetTextLed)
{
    Driver d;
    d.run(10000);
    d.word(9000);
    d.word(9500);
    d.run(13000);
    ASSERT_EQ(d.spans.size(), 1u);
    d.run(20000, false, false);
    d.run(21000, true, false);
    EXPECT_FALSE(d.tracker.textLed());
}
