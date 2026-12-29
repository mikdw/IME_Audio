#include <gtest/gtest.h>

#include <QFile>
#include <QTemporaryDir>

#include "config/AppConfig.h"
#include "engine/EngineLiveSpeech.h"

using EngineProtocol::Message;
using EngineProtocol::Type;

namespace {

constexpr int kRate = 16000;

QByteArray audio(double seconds, char fill = 1)
{
    return QByteArray(qsizetype(seconds * kRate) * 2, fill);
}

// 不启动真实进程：记录交给引擎的消息，回应由测试喂进来
class FakeLive : public EngineLiveSpeech {
public:
    FakeLive(const AppConfig& config, const QString& vad) : EngineLiveSpeech(QStringLiteral("engine"), config, [vad] { return vad; }) {}

    QList<Message> sent;
    int starts = 0;
    int kills = 0;
    qint64 clock = 0;
    bool unusable = false;
    // 主程序在等的时候引擎做了什么；没有就当作一直不回应
    std::function<void()> whileWaiting;

    using EngineLiveSpeech::exitIfIdle;
    using EngineLiveSpeech::onMessage;
    using EngineLiveSpeech::tick;

    void crash() { onEngineGone(QStringLiteral("test")); }
    void ticks(int n) { for (int i = 0; i < n; ++i) tick(); }

    void reply(Type type, qint64 position = 0, bool ok = true, const QByteArray& pcm = {}, quint64 id = 0)
    {
        Message m;
        m.type = type;
        m.position = position;
        m.ok = ok;
        m.audio = pcm;
        m.id = id;
        onMessage(m);
    }
    void captionDone(const QString& repo, bool ok = true)
    {
        Message m;
        m.type = Type::CaptionDone;
        m.repoId = repo;
        m.ok = ok;
        onMessage(m);
    }
    int count(Type type) const
    {
        return int(std::count_if(sent.begin(), sent.end(), [type](const Message& m) { return m.type == type; }));
    }
    const Message& last(Type type) const
    {
        for (qsizetype i = sent.size() - 1; i >= 0; --i) if (sent[i].type == type) return sent[i];
        static const Message none;
        return none;
    }
    // 送出去的录音按先后接起来
    QByteArray sentAudio() const
    {
        QByteArray all;
        for (const Message& m : sent) if (m.type == Type::Audio) all += m.audio;
        return all;
    }

protected:
    void startEngine() override
    {
        ++starts;
        if (unusable) onEngineUnusable(QStringLiteral("test"));
    }
    void send(const Message& message) override { sent.append(message); }
    void killEngine() override { ++kills; }
    void waitEngine(int ms) override
    {
        if (auto act = std::exchange(whileWaiting, {})) act();
        else clock += ms;
    }
    qint64 nowMs() const override { return clock; }
};

class EngineLiveSpeechTest : public ::testing::Test {
protected:
    EngineLiveSpeechTest() : vad(dir.filePath(QStringLiteral("vad.onnx"))), live(config, vad)
    {
        QFile f(vad);
        EXPECT_TRUE(f.open(QIODevice::WriteOnly));
        QObject::connect(&live, &LiveSpeech::sentenceReady, [this](const QByteArray& pcm, qint64 end) {
            sentences.append({ pcm, end });
        });
        QObject::connect(&live, &LiveSpeech::errorOccurred, [this](const QString& title, const QString&) { errors << title; });
        QObject::connect(&live, &LiveSpeech::captionsReady, [this](const QString& repo, bool ok) {
            captions << repo + (ok ? "+" : "-");
        });
        QObject::connect(&live, &LiveSpeech::speechStarted, [this]() { speaking << true; });
        QObject::connect(&live, &LiveSpeech::speechEnded, [this]() { speaking << false; });
    }

    void begin()
    {
        live.whileWaiting = [this] { live.reply(Type::DetectorDone); };
        ASSERT_TRUE(live.ensureDetector(800));
    }
    void record(double seconds, char fill = 1, bool segment = true)
    {
        const QByteArray pcm = audio(seconds, fill);
        live.acceptAudio(pcm, position, segment);
        position += pcm.size() / 2;
    }

    QTemporaryDir dir;
    QString vad;
    AppConfig config;
    FakeLive live;
    qint64 position = 0;
    QList<LiveSpeech::Sentence> sentences;
    QStringList errors;
    QStringList captions;
    QList<bool> speaking;
};

TEST_F(EngineLiveSpeechTest, StartsTheEngineOnlyWhenRecording)
{
    config.continuousMode = false;
    live.reloadDetector(500);
    live.unloadCaptions(false);
    EXPECT_EQ(live.starts, 0);
    begin();
    EXPECT_EQ(live.starts, 1);
    EXPECT_EQ(live.last(Type::Detector).silenceMs, 800);
}

TEST_F(EngineLiveSpeechTest, AutoListeningPreparesTheDetectorBeforehand)
{
    config.continuousMode = true;
    live.reloadDetector(500);
    EXPECT_EQ(live.starts, 1);
    live.reply(Type::DetectorDone);
    const qint64 before = live.clock;
    EXPECT_TRUE(live.ensureDetector(500));
    EXPECT_EQ(live.clock, before);
}

TEST_F(EngineLiveSpeechTest, BrokenVadModelIsOnlyReportedWhenRecording)
{
    config.continuousMode = true;
    live.reloadDetector(500);
    live.reply(Type::DetectorDone, 0, false);
    EXPECT_TRUE(errors.isEmpty());
    live.whileWaiting = [this] { live.reply(Type::DetectorDone, 0, false); };
    EXPECT_FALSE(live.ensureDetector(500));
    EXPECT_EQ(errors.size(), 1);
}

TEST_F(EngineLiveSpeechTest, RestartAfterIdleDoesNotDelayTheRecording)
{
    begin();
    live.whileWaiting = [this] { live.reply(Type::FinishDone, 0, true, {}, live.last(Type::Finish).id); };
    live.finishSession();
    live.exitIfIdle();
    const qint64 before = live.clock;
    EXPECT_TRUE(live.ensureDetector(800));
    EXPECT_EQ(live.clock, before);
    EXPECT_EQ(live.starts, 2);
    record(1);
    EXPECT_EQ(live.sentAudio(), audio(1));
}

TEST_F(EngineLiveSpeechTest, MissingVadModelRefusesToRecord)
{
    QFile::remove(vad);
    EXPECT_FALSE(live.ensureDetector(800));
    EXPECT_EQ(errors, QStringList{ QStringLiteral("录音启动失败") });
    EXPECT_EQ(live.starts, 0);
}

TEST_F(EngineLiveSpeechTest, BrokenVadModelRefusesToRecordOnce)
{
    live.whileWaiting = [this] { live.reply(Type::DetectorDone, 0, false); };
    EXPECT_FALSE(live.ensureDetector(800));
    EXPECT_EQ(errors.size(), 1);
}

TEST_F(EngineLiveSpeechTest, VadModelThatCrashesTheEngineRefusesToRecord)
{
    live.whileWaiting = [this] { live.crash(); live.crash(); live.crash(); };
    EXPECT_FALSE(live.ensureDetector(800));
    EXPECT_EQ(errors.size(), 1);
    // 再按一次会再试
    begin();
}

TEST_F(EngineLiveSpeechTest, SlowEngineDoesNotBlockTheStart)
{
    EXPECT_TRUE(live.ensureDetector(800));   // 一直没回应
    EXPECT_LE(live.clock, EngineLiveSpeech::kStartWaitMs);
    record(1);
    EXPECT_EQ(live.sentAudio().size(), audio(1).size());
}

TEST_F(EngineLiveSpeechTest, CrashReplaysOnlyWhatHasNoSentenceYet)
{
    begin();
    record(2, 1);
    record(1, 2);
    live.reply(Type::Speaking, 0, true);
    live.reply(Type::Sentence, 2 * kRate, true, audio(2, 1));
    ASSERT_EQ(sentences.size(), 1);
    live.sent.clear();
    live.crash();
    EXPECT_EQ(live.starts, 2);
    EXPECT_EQ(live.sent.first().type, Type::Detector);
    EXPECT_EQ(live.sentAudio(), audio(1, 2));
    // 位置也要接得上，否则断句会重新起算
    qint64 expected = 2 * kRate;
    for (const Message& m : live.sent) {
        if (m.type != Type::Audio) continue;
        EXPECT_EQ(m.position, expected);
        EXPECT_LE(m.audio.size() / 2, kRate / 10);
        expected += m.audio.size() / 2;
    }
    EXPECT_TRUE(errors.isEmpty());
    EXPECT_EQ(sentences.size(), 1);
}

TEST_F(EngineLiveSpeechTest, QuietAudioIsNotKeptForever)
{
    begin();
    for (int i = 0; i < 60; ++i) {
        record(1);
        live.reply(Type::Segmented, position);
    }
    live.sent.clear();
    live.crash();
    EXPECT_EQ(live.sentAudio().size(), audio(15).size());
}

TEST_F(EngineLiveSpeechTest, SpeechIsKeptWholeUntilItsSentence)
{
    begin();
    record(1);
    live.reply(Type::Speaking, 0, true);
    for (int i = 0; i < 20; ++i) {
        record(1);
        live.reply(Type::Segmented, position);
    }
    live.sent.clear();
    live.crash();
    EXPECT_EQ(live.sentAudio().size(), audio(21).size());
}

TEST_F(EngineLiveSpeechTest, SameRecordingCrashingTwiceIsHandedOverWhole)
{
    begin();
    record(3, 5);
    live.crash();
    EXPECT_TRUE(sentences.isEmpty());
    live.crash();
    ASSERT_EQ(sentences.size(), 1);
    EXPECT_EQ(sentences[0].pcm, audio(3, 5));
    EXPECT_EQ(sentences[0].end, 3 * kRate);
    // 后面的照常断句
    live.sent.clear();
    record(1, 6);
    EXPECT_EQ(live.sentAudio(), audio(1, 6));
}

TEST_F(EngineLiveSpeechTest, CaptionsAreGivenUpBeforeSegmentation)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    live.captionDone(QStringLiteral("cap"));
    begin();
    record(1);
    live.crash();
    EXPECT_EQ(live.last(Type::CaptionLoad).repoId, QStringLiteral("cap"));
    live.sent.clear();
    live.crash();
    EXPECT_EQ(captions.last(), QStringLiteral("cap-"));
    EXPECT_EQ(live.count(Type::CaptionLoad), 0);
    EXPECT_EQ(live.sentAudio(), audio(1));
    EXPECT_TRUE(sentences.isEmpty());
    // 冷却期内不再试，过后可以
    live.loadCaptions(QStringLiteral("cap"), 1);
    EXPECT_EQ(live.count(Type::CaptionLoad), 0);
    live.clock += EngineLiveSpeech::kCaptionCooldownMs;
    live.loadCaptions(QStringLiteral("cap"), 1);
    EXPECT_EQ(live.count(Type::CaptionLoad), 1);
}

TEST_F(EngineLiveSpeechTest, RedownloadedCaptionModelIsTriedAtOnce)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    live.crash();
    live.crash();
    EXPECT_TRUE(live.captionRepoId().isEmpty());
    live.unloadCaptions(true);
    live.loadCaptions(QStringLiteral("cap"), 1);
    EXPECT_EQ(live.captionRepoId(), QStringLiteral("cap"));
}

TEST_F(EngineLiveSpeechTest, KeepsRecordingWithoutTheEngineAfterThreeCrashes)
{
    begin();
    record(1);
    for (int i = 0; i < 3; ++i) { record(1); live.crash(); }
    EXPECT_EQ(errors, QStringList{ QStringLiteral("自动断句已暂停") });
    const int starts = live.starts;
    // 交出去的加上最后剩下的，正好是全部录音
    for (int i = 0; i < 50; ++i) record(1, char(i % 7 + 1));
    EXPECT_EQ(live.starts, starts);
    qint64 end = 0;
    for (const auto& s : live.finishSession()) sentences.append(s);
    for (const auto& s : sentences) {
        EXPECT_EQ(s.end - s.pcm.size() / 2, end);
        EXPECT_LE(s.pcm.size() / 2, qint64(config.audio.maxSegmentMs) * kRate / 1000);
        end = s.end;
    }
    EXPECT_EQ(end, position);
    // 看不出有没有人说话时按一直在说，结束时收回
    EXPECT_EQ(speaking, (QList<bool>{ true, false }));
    begin();
    EXPECT_EQ(live.starts, starts + 1);
}

TEST_F(EngineLiveSpeechTest, CrashesFarApartDoNotAddUp)
{
    begin();
    for (int i = 0; i < 6; ++i) {
        record(1);
        live.crash();
        live.clock += EngineLiveSpeech::kCrashWindowMs;
    }
    EXPECT_TRUE(errors.isEmpty());
    EXPECT_TRUE(sentences.isEmpty());
}

TEST_F(EngineLiveSpeechTest, MissingEngineProgramStillRecords)
{
    begin();
    record(1);
    live.unusable = true;
    live.crash();
    EXPECT_EQ(errors, QStringList{ QStringLiteral("自动断句无法启动") });
    const auto rest = live.finishSession();
    ASSERT_EQ(rest.size(), 1);
    EXPECT_EQ(rest[0].pcm, audio(1));
}

TEST_F(EngineLiveSpeechTest, FinishReturnsEarlierSentencesFirst)
{
    begin();
    record(3);
    live.whileWaiting = [this] {
        const quint64 id = live.last(Type::Finish).id;
        live.reply(Type::Sentence, kRate, true, audio(1, 1));
        live.reply(Type::Sentence, 3 * kRate, true, audio(2, 2), id);
        live.reply(Type::FinishDone, 0, true, {}, id);
    };
    const auto rest = live.finishSession();
    ASSERT_EQ(sentences.size(), 1);
    ASSERT_EQ(rest.size(), 1);
    EXPECT_EQ(rest[0].pcm, audio(2, 2));
    EXPECT_EQ(rest[0].end, 3 * kRate);
}

TEST_F(EngineLiveSpeechTest, FinishHasATimeLimitAndLosesNothing)
{
    begin();
    record(3, 4);
    const qint64 before = live.clock;
    const auto rest = live.finishSession();
    EXPECT_LE(live.clock - before, EngineLiveSpeech::kFinishWaitMs);
    ASSERT_EQ(rest.size(), 1);
    EXPECT_EQ(rest[0].pcm, audio(3, 4));
    EXPECT_EQ(live.kills, 1);   // 迟到的回应不会再来
}

TEST_F(EngineLiveSpeechTest, CrashWhileFinishingHandsOverEverythingOnce)
{
    begin();
    record(3, 4);
    live.whileWaiting = [this] {
        live.reply(Type::Sentence, kRate, true, audio(1, 4), live.last(Type::Finish).id);
        live.crash();
    };
    const auto rest = live.finishSession();
    ASSERT_EQ(rest.size(), 1);
    EXPECT_EQ(rest[0].pcm, audio(3, 4));
}

TEST_F(EngineLiveSpeechTest, SilenceIsNotHandedOverWhenFinishingFails)
{
    begin();
    record(3);
    live.reply(Type::Segmented, position);
    EXPECT_TRUE(live.finishSession().isEmpty());
}

TEST_F(EngineLiveSpeechTest, StuckEngineIsReplacedAndTheAudioResent)
{
    begin();
    record(2);
    live.sent.clear();
    live.ticks(EngineLiveSpeech::kSegmentLimitSec - 1);
    EXPECT_EQ(live.kills, 0);
    live.ticks(1);
    EXPECT_EQ(live.kills, 1);
    EXPECT_EQ(live.sentAudio(), audio(2));
}

TEST_F(EngineLiveSpeechTest, EngineThatKeepsUpIsNeverReplaced)
{
    begin();
    for (int i = 0; i < 40; ++i) {
        record(1);
        live.reply(Type::Segmented, position);
        live.tick();
    }
    live.ticks(100);   // 暂停录音，没有新的要做
    EXPECT_EQ(live.kills, 0);
}

TEST_F(EngineLiveSpeechTest, StuckCaptionsAreReplacedToo)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    live.captionDone(QStringLiteral("cap"));
    begin();
    for (int i = 0; i < EngineLiveSpeech::kCaptionLimitSec; ++i) {
        record(0.1);
        live.reply(Type::Segmented, position);
        live.tick();
    }
    EXPECT_EQ(live.kills, 1);
}

TEST_F(EngineLiveSpeechTest, CaptionsResumeWithTheCurrentSentence)
{
    live.loadCaptions(QStringLiteral("cap"), 2);
    live.captionDone(QStringLiteral("cap"));
    begin();
    record(1);
    live.cutCaptions(7, kRate, 0);
    live.sent.clear();
    live.crash();
    EXPECT_EQ(live.last(Type::CaptionLoad).threads, 2);
    EXPECT_EQ(live.last(Type::CaptionRestart).epoch, 7u);
    EXPECT_EQ(captions.size(), 1);   // 重启不当作一次失败来提示
}

TEST_F(EngineLiveSpeechTest, UndividedRecordingWithoutCaptionsNeedsNoEngine)
{
    record(5, 1, false);
    EXPECT_EQ(live.starts, 0);
    live.endSession();
}

TEST_F(EngineLiveSpeechTest, UndividedRecordingIsNotAffectedByCrashes)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    record(5, 1, false);
    for (int i = 0; i < 4; ++i) live.crash();
    record(5, 1, false);
    live.endSession();
    EXPECT_TRUE(sentences.isEmpty());
    EXPECT_TRUE(errors.isEmpty());
    EXPECT_EQ(captions.last(), QStringLiteral("cap-"));
}

TEST_F(EngineLiveSpeechTest, UnloadingCaptionsWhenIdleEndsTheProcess)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    live.captionDone(QStringLiteral("cap"));
    live.unloadCaptions(false);
    EXPECT_EQ(live.kills, 1);
}

TEST_F(EngineLiveSpeechTest, UnloadingCaptionsWhileRecordingKeepsSegmenting)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    begin();
    record(1);
    live.unloadCaptions(false);
    EXPECT_EQ(live.kills, 0);
    EXPECT_EQ(live.count(Type::CaptionUnload), 1);
}

TEST_F(EngineLiveSpeechTest, IdleProcessEndsButNeverDuringARecording)
{
    begin();
    record(1);
    live.exitIfIdle();
    EXPECT_EQ(live.kills, 0);
    live.whileWaiting = [this] { live.reply(Type::FinishDone, 0, true, {}, live.last(Type::Finish).id); };
    live.finishSession();
    live.exitIfIdle();
    EXPECT_EQ(live.kills, 1);
}

TEST_F(EngineLiveSpeechTest, HearsSpeechAsksTheEngineAndGivesUpInTime)
{
    begin();
    live.whileWaiting = [this] { live.reply(Type::Heard, 0, false, {}, live.last(Type::HearsSpeech).id); };
    EXPECT_FALSE(live.hearsSpeech(audio(1)));
    const qint64 before = live.clock;
    EXPECT_TRUE(live.hearsSpeech(audio(1)));
    EXPECT_LE(live.clock - before, EngineLiveSpeech::kHearWaitMs);
}

TEST_F(EngineLiveSpeechTest, SpeakingIsNotRepeatedWhileReplaying)
{
    begin();
    record(1);
    live.reply(Type::Speaking, 0, true);
    live.reply(Type::Segmented, position);
    live.crash();
    live.reply(Type::Speaking, 0, true);
    live.reply(Type::Speaking, 0, false);
    live.reply(Type::Speaking, 0, true);
    live.reply(Type::Segmented, position);
    EXPECT_EQ(speaking, QList<bool>{ true });
}

TEST_F(EngineLiveSpeechTest, SpeakingEndsIfTheReplayHeardNothing)
{
    begin();
    record(1);
    live.reply(Type::Speaking, 0, true);
    live.crash();
    live.reply(Type::Segmented, position);
    EXPECT_EQ(speaking, (QList<bool>{ true, false }));
}

}
