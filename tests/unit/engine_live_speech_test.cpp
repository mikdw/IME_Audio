#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>
#include <csignal>

#include "config/AppConfig.h"
#include "engine/EngineLiveSpeech.h"
#include "engine/EngineProcess.h"
#include "synthetic_voice.h"

using EngineProtocol::Message;
using EngineProtocol::Type;

namespace {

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

TEST_F(EngineLiveSpeechTest, CrashingAtTheStartStillRecordsInFixedLengths)
{
    live.whileWaiting = [this] { live.crash(); live.crash(); live.crash(); };
    EXPECT_TRUE(live.ensureDetector(800));
    EXPECT_EQ(errors, QStringList{ QStringLiteral("自动断句已暂停") });
    record(3, 3);
    const auto rest = live.finishSession();
    ASSERT_EQ(rest.size(), 1);
    EXPECT_EQ(rest[0].pcm, audio(3, 3));
    begin();   // 下次录音会再试
    EXPECT_EQ(errors.size(), 1);
}

TEST_F(EngineLiveSpeechTest, DetectorFailingBeforeTheFirstAudioLosesNothing)
{
    EXPECT_TRUE(live.ensureDetector(800));   // 等满了，先录着
    live.reply(Type::DetectorDone, 0, false);
    EXPECT_EQ(errors, QStringList{ QStringLiteral("自动断句不可用") });
    record(5, 3);
    const auto rest = live.finishSession();
    ASSERT_EQ(rest.size(), 1);
    EXPECT_EQ(rest[0].pcm, audio(5, 3));
}

TEST_F(EngineLiveSpeechTest, BrokenVadModelDoesNotStopCaptionsOfAnUndividedRecording)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    record(1, 1, false);
    live.reply(Type::DetectorDone, 0, false);
    record(1, 1, false);
    EXPECT_EQ(live.kills, 0);
    EXPECT_EQ(live.sentAudio(), audio(2));
    EXPECT_TRUE(errors.isEmpty());
}

TEST_F(EngineLiveSpeechTest, SettingsChangedAfterGivingUpDoNotRestartTheEngine)
{
    config.continuousMode = true;
    begin();
    record(1);
    for (int i = 0; i < 3; ++i) live.crash();
    const int starts = live.starts;
    live.reloadDetector(300);
    EXPECT_EQ(live.starts, starts);
}

TEST_F(EngineLiveSpeechTest, StuckCaptionModelIsGivenUpAfterOneTry)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    live.reply(Type::DetectorDone);
    live.ticks(EngineLiveSpeech::kCaptionLoadLimitSec);
    EXPECT_EQ(captions, QStringList{ QStringLiteral("cap-") });
    EXPECT_EQ(live.kills, 1);
    EXPECT_EQ(live.starts, 1);
}

TEST_F(EngineLiveSpeechTest, SilenceIsNotHandedOverWhenItCrashesTwice)
{
    begin();
    for (int i = 0; i < 20; ++i) {
        record(1);
        live.reply(Type::Segmented, position);
    }
    live.crash();
    live.crash();
    EXPECT_TRUE(sentences.isEmpty());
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
    live.forgetCaptionFailure();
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

TEST_F(EngineLiveSpeechTest, SpeechAlreadyHeardIsHandedOverWhenFinishingFails)
{
    begin();
    record(3, 4);
    live.reply(Type::Speaking, 0, true);
    live.reply(Type::Segmented, position);   // 全听过了，还没成句
    const auto rest = live.finishSession();
    ASSERT_EQ(rest.size(), 1);
    EXPECT_EQ(rest[0].pcm, audio(3, 4));
}

TEST_F(EngineLiveSpeechTest, SilenceAfterASentenceOrAnOldNoiseIsNotHandedOver)
{
    begin();
    record(2);
    live.reply(Type::Speaking, 0, true);
    live.reply(Type::Speaking, 0, false);
    live.reply(Type::Sentence, position, true, audio(2));
    live.reply(Type::Segmented, position);
    record(1);
    live.reply(Type::Segmented, position);
    EXPECT_TRUE(live.finishSession().isEmpty());

    begin();
    record(1);
    live.reply(Type::Speaking, 0, true);     // 一声响，没成句
    live.reply(Type::Segmented, position);
    live.reply(Type::Speaking, 0, false);
    for (int i = 0; i < 30; ++i) {
        record(1);
        live.reply(Type::Segmented, position);
    }
    EXPECT_TRUE(live.finishSession().isEmpty());
}

TEST_F(EngineLiveSpeechTest, HeardSilenceStaysHeardAcrossARestart)
{
    begin();
    record(5);
    live.reply(Type::Segmented, position);
    live.crash();
    EXPECT_TRUE(live.finishSession().isEmpty());
}

TEST_F(EngineLiveSpeechTest, NextRecordingDoesNotRepeatTheLastOne)
{
    begin();
    record(3, 4);
    live.whileWaiting = [this] { live.reply(Type::FinishDone, 0, true, {}, live.last(Type::Finish).id); };
    live.finishSession();
    begin();
    record(1, 5);
    live.sent.clear();
    live.crash();
    EXPECT_EQ(live.sentAudio(), audio(1, 5));
}

TEST_F(EngineLiveSpeechTest, StuckLoadsAreNoticed)
{
    config.continuousMode = true;
    live.reloadDetector(500);
    live.ticks(EngineLiveSpeech::kDetectorLimitSec - 1);
    EXPECT_EQ(live.kills, 0);
    live.ticks(1);
    EXPECT_EQ(live.kills, 1);
}

TEST_F(EngineLiveSpeechTest, SlowButMovingEngineIsNotReplaced)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    live.captionDone(QStringLiteral("cap"));
    begin();
    record(60);   // 一直落后，但一直在前进
    for (int i = 1; i <= 10; ++i) {
        live.ticks(EngineLiveSpeech::kSegmentLimitSec - 1);
        live.reply(Type::Segmented, i * kRate);
        live.reply(Type::Captioned, i * kRate);
    }
    EXPECT_EQ(live.kills, 0);
}

TEST_F(EngineLiveSpeechTest, LongUndividedRecordingKeepsOnlyItsTail)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    for (int i = 0; i < 100; ++i) record(1, 1, false);
    live.sent.clear();
    live.crash();
    EXPECT_EQ(live.sentAudio().size(), audio(30).size());
}

TEST_F(EngineLiveSpeechTest, CaptionsArePreparedAgainAfterAFailedStop)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    live.captionDone(QStringLiteral("cap"));
    begin();
    record(1);
    live.finishSession();   // 超时
    EXPECT_EQ(live.starts, 2);
    EXPECT_EQ(live.last(Type::CaptionLoad).repoId, QStringLiteral("cap"));
    // 检测器还没好时不去问，免得停止录音多等
    const qint64 before = live.clock;
    EXPECT_TRUE(live.hearsSpeech(audio(1)));
    EXPECT_EQ(live.clock, before);
    live.reply(Type::DetectorDone);
    live.hearsSpeech(audio(1));
    EXPECT_EQ(live.starts, 3);
    live.exitIfIdle();      // 字幕模型装着就留着
    EXPECT_EQ(live.kills, 2);
}

TEST_F(EngineLiveSpeechTest, AnswersToSomethingElseAreIgnored)
{
    begin();
    record(2, 4);
    live.whileWaiting = [this] {
        const quint64 id = live.last(Type::Finish).id;
        live.reply(Type::FinishDone, 0, true, {}, id + 100);
        live.whileWaiting = [this, id] {
            live.reply(Type::Sentence, position, true, audio(2, 4), id);
            live.reply(Type::FinishDone, 0, true, {}, id);
        };
    };
    EXPECT_EQ(live.finishSession().size(), 1);

    live.loadCaptions(QStringLiteral("new"), 1);
    live.captionDone(QStringLiteral("old"), false);
    EXPECT_TRUE(captions.isEmpty());
    EXPECT_EQ(live.captionRepoId(), QStringLiteral("new"));
    live.captionDone(QStringLiteral("new"), false);
    EXPECT_TRUE(live.captionRepoId().isEmpty());
}

TEST_F(EngineLiveSpeechTest, CaptionEventsReachTheEngine)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    live.cutCaptions(3, 500, 200);
    EXPECT_EQ(live.last(Type::CaptionCut).epoch, 3u);
    EXPECT_EQ(live.last(Type::CaptionCut).position, 500);
    EXPECT_EQ(live.last(Type::CaptionCut).begin, 200);
    live.setFinalText(2, QStringLiteral("text"));
    EXPECT_EQ(live.last(Type::CaptionFinal).epoch, 2u);
    EXPECT_EQ(live.last(Type::CaptionFinal).text, QStringLiteral("text"));
}

TEST_F(EngineLiveSpeechTest, SettingsReachTheEngine)
{
    config.audio.voiceThreshold = 321;
    config.audio.minRecordMs = 222;
    config.audio.maxSegmentMs = 7000;
    begin();
    const Message first = live.last(Type::Detector);
    EXPECT_EQ(first.vadPath, vad);
    EXPECT_EQ(first.voiceThreshold, 321);
    EXPECT_EQ(first.minRecordMs, 222);
    EXPECT_EQ(first.maxSegmentMs, 7000);
    config.audio.voiceThreshold = 400;
    live.reloadDetector(650);
    EXPECT_EQ(live.last(Type::Detector).voiceThreshold, 400);
    EXPECT_EQ(live.last(Type::Detector).silenceMs, 650);
}

TEST_F(EngineLiveSpeechTest, EachRecordingStartsWithACleanCrashCount)
{
    begin();
    record(1);
    live.crash();
    live.crash();
    live.whileWaiting = [this] { live.reply(Type::DetectorDone); };
    live.finishSession();
    live.exitIfIdle();
    begin();
    record(1);
    live.crash();
    EXPECT_TRUE(errors.isEmpty());
}

TEST_F(EngineLiveSpeechTest, FixedLengthPiecesAreCutNearTheEnd)
{
    begin();
    for (int i = 0; i < 3; ++i) { record(0.1); live.crash(); }
    for (int i = 0; i < 60; ++i) record(1, char(i % 5 + 1));
    ASSERT_GE(sentences.size(), 2);
    for (const auto& s : sentences.mid(1)) EXPECT_GE(s.pcm.size() / 2, qint64(config.audio.maxSegmentMs) * kRate / 2000);
}

TEST_F(EngineLiveSpeechTest, ProcessLeftOverFromAFailedCaptionModelGoesAway)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    live.captionDone(QStringLiteral("cap"), false);
    bool armed = false;
    for (const QTimer* t : live.findChildren<QTimer*>()) armed |= t->isSingleShot() && t->isActive();
    EXPECT_TRUE(armed);
}

TEST_F(EngineLiveSpeechTest, WatchdogRunsWhileTheEngineDoes)
{
    const auto watching = [this] {
        for (const QTimer* t : live.findChildren<QTimer*>()) if (!t->isSingleShot() && t->isActive()) return true;
        return false;
    };
    EXPECT_FALSE(watching());
    begin();
    EXPECT_TRUE(watching());
    live.crash();
    EXPECT_TRUE(watching());
}

TEST_F(EngineLiveSpeechTest, ClearedCaptionsStayClearedAfterARestart)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    live.restartCaptions(9);
    live.sent.clear();
    live.crash();
    EXPECT_EQ(live.last(Type::CaptionRestart).epoch, 9u);
}

TEST_F(EngineLiveSpeechTest, GivingUpCountsAsSpeakingAtOnce)
{
    begin();
    record(1);
    for (int i = 0; i < 3; ++i) { live.crash(); record(0.1); }
    EXPECT_EQ(speaking, QList<bool>{ true });
}

// ---- 这句说完没有的判断模型 ----

class ScorerTest : public EngineLiveSpeechTest {
protected:
    void ready()
    {
        begin();
        live.loadScorer(QStringLiteral("eou"));
        live.reply(Type::ScorerDone);
    }
    // 打分时引擎依次做这些事，最后给出分数
    void answer(float score, const std::function<void()>& before = {})
    {
        live.whileWaiting = [this, score, before] {
            if (before) before();
            Message m;
            m.type = Type::Scored;
            m.id = live.last(Type::Score).id;
            m.score = score;
            live.onMessage(m);
        };
    }
    float score() { return live.completeProbability(QStringLiteral("我想")); }
};

TEST_F(ScorerTest, NotAvailableUntilLoaded)
{
    live.loadScorer(QStringLiteral("eou"));
    EXPECT_EQ(live.starts, 0);                      // 不为它单独启动引擎
    EXPECT_FLOAT_EQ(score(), -1.f);
    begin();
    ASSERT_EQ(live.count(Type::ScorerLoad), 1);     // 断句装好后才装它
    EXPECT_EQ(live.last(Type::ScorerLoad).modelPath, QStringLiteral("eou"));
    EXPECT_FLOAT_EQ(score(), -1.f);
    EXPECT_EQ(live.count(Type::Score), 0);
    live.reply(Type::ScorerDone);
    answer(0.25f);
    EXPECT_FLOAT_EQ(score(), 0.25f);
    EXPECT_EQ(live.last(Type::Score).text, QStringLiteral("我想"));
}

TEST_F(ScorerTest, WaitsForTheCaptionModelToLoadFirst)
{
    begin();
    live.loadCaptions(QStringLiteral("cap"), 1);
    live.loadScorer(QStringLiteral("eou"));
    EXPECT_EQ(live.count(Type::ScorerLoad), 0);
    live.captionDone(QStringLiteral("cap"));
    EXPECT_EQ(live.count(Type::ScorerLoad), 1);
}

TEST_F(ScorerTest, LateAnswersAreNotWaitedForAndNotMixedUp)
{
    ready();
    const qint64 before = live.clock;
    EXPECT_FLOAT_EQ(score(), -1.f);
    EXPECT_EQ(live.clock - before, EngineLiveSpeech::kScoreWaitMs);
    EXPECT_FLOAT_EQ(score(), -1.f);                 // 上次的还没回来，不再问，也不再等
    EXPECT_EQ(live.count(Type::Score), 1);
    EXPECT_EQ(live.clock - before, EngineLiveSpeech::kScoreWaitMs);
    Message late;
    late.type = Type::Scored;
    late.id = live.last(Type::Score).id;
    late.score = 0.1f;
    live.onMessage(late);
    answer(0.9f, [this, late] { live.onMessage(late); });
    EXPECT_FLOAT_EQ(score(), 0.9f);
}

TEST_F(ScorerTest, NothingElseHappensWhileScoring)
{
    ready();
    record(2);
    answer(0.5f, [this] { live.reply(Type::Sentence, kRate, true, audio(1)); });
    EXPECT_FLOAT_EQ(score(), 0.5f);
    EXPECT_TRUE(sentences.isEmpty());               // 调用方还没处理完上一句
    QCoreApplication::processEvents();
    ASSERT_EQ(sentences.size(), 1);
    EXPECT_EQ(sentences[0].end, kRate);
}

TEST_F(ScorerTest, DeferredMessagesStayAheadOfNewOnes)
{
    ready();
    record(3);
    answer(0.5f, [this] { live.reply(Type::Sentence, kRate, true, audio(1)); });
    score();
    live.reply(Type::Sentence, 2 * kRate, true, audio(1));
    QCoreApplication::processEvents();
    ASSERT_EQ(sentences.size(), 2);
    EXPECT_LT(sentences[0].end, sentences[1].end);
}

TEST_F(ScorerTest, CrashWhileScoringDropsOnlyTheScorer)
{
    ready();
    record(1);
    live.whileWaiting = [this] { live.crash(); };
    EXPECT_FLOAT_EQ(score(), -1.f);
    EXPECT_EQ(live.starts, 1);
    QCoreApplication::processEvents();
    EXPECT_EQ(live.starts, 2);
    live.reply(Type::DetectorDone);
    EXPECT_EQ(live.count(Type::ScorerLoad), 1);     // 不再装
    EXPECT_FLOAT_EQ(score(), -1.f);
    // 不算在断句头上：之后还能再崩两次
    live.crash();
    live.crash();
    EXPECT_TRUE(errors.isEmpty());
    EXPECT_EQ(live.starts, 4);
}

TEST_F(ScorerTest, StoppingRightAfterACrashWhileScoringLosesNothing)
{
    ready();
    record(2, 7);
    live.whileWaiting = [this] { live.crash(); };
    score();
    const qint64 before = live.clock;
    const auto rest = live.finishSession();         // 还没回到事件循环就停止录音
    EXPECT_LE(live.clock - before, EngineLiveSpeech::kFinishWaitMs);
    ASSERT_EQ(rest.size(), 1);
    EXPECT_EQ(rest[0].pcm, audio(2, 7));
}

TEST_F(ScorerTest, CrashWhileLoadingItIsBlamedOnIt)
{
    begin();
    live.loadScorer(QStringLiteral("eou"));
    live.crash();
    live.reply(Type::DetectorDone);
    EXPECT_EQ(live.count(Type::ScorerLoad), 1);
}

TEST_F(ScorerTest, LoadedAgainAfterAnUnrelatedCrash)
{
    ready();
    live.crash();
    live.reply(Type::DetectorDone);
    EXPECT_EQ(live.count(Type::ScorerLoad), 2);
}

TEST_F(ScorerTest, UnreadableModelIsNotTriedAgain)
{
    begin();
    live.loadScorer(QStringLiteral("eou"));
    live.reply(Type::ScorerDone, 0, false);
    live.crash();
    live.reply(Type::DetectorDone);
    EXPECT_EQ(live.count(Type::ScorerLoad), 1);
}

TEST_F(ScorerTest, MessagesRightAfterTheScoreAlsoWait)
{
    ready();
    record(3);
    live.whileWaiting = [this] {
        live.reply(Type::Sentence, kRate, true, audio(1));
        answer(0.2f);
        std::exchange(live.whileWaiting, {})();
        live.reply(Type::Sentence, 2 * kRate, true, audio(1));   // 同一次读到的下一条
        live.crash();
    };
    EXPECT_FLOAT_EQ(score(), 0.2f);
    EXPECT_TRUE(sentences.isEmpty());
    EXPECT_EQ(live.starts, 1);
    QCoreApplication::processEvents();
    ASSERT_EQ(sentences.size(), 2);
    EXPECT_LT(sentences[0].end, sentences[1].end);
    EXPECT_EQ(live.starts, 2);
    live.reply(Type::DetectorDone);
    EXPECT_EQ(live.count(Type::ScorerLoad), 2);     // 分数已经给了才崩，不怪它
}

TEST_F(ScorerTest, StuckWhileScoringIsBlamedOnIt)
{
    live.loadCaptions(QStringLiteral("cap"), 1);
    begin();
    live.captionDone(QStringLiteral("cap"));
    live.loadScorer(QStringLiteral("eou"));
    live.reply(Type::ScorerDone);
    captions.clear();
    for (int round = 0; round < 2; ++round) {
        record(1);
        score();
        record(1);
        live.ticks(EngineLiveSpeech::kSegmentLimitSec);
        live.reply(Type::DetectorDone);
        live.captionDone(QStringLiteral("cap"));
        captions.clear();
        if (round == 0) EXPECT_EQ(live.starts, 2);
    }
    EXPECT_EQ(live.count(Type::ScorerLoad), 1);
    EXPECT_EQ(live.captionRepoId(), QStringLiteral("cap"));   // 第二次卡住才算在别的头上，还没到停用
    EXPECT_TRUE(errors.isEmpty());
}

TEST_F(ScorerTest, StoppingWhileItIsStuckDropsIt)
{
    ready();
    record(2);
    score();
    EXPECT_EQ(live.finishSession().size(), 1);
    ASSERT_TRUE(live.ensureDetector(800));
    live.reply(Type::DetectorDone);
    EXPECT_EQ(live.count(Type::ScorerLoad), 1);
}

TEST_F(ScorerTest, CrashAfterTheWaitEndedIsStillBlamedOnIt)
{
    ready();
    record(1);
    score();
    live.crash();
    live.reply(Type::DetectorDone);
    EXPECT_EQ(live.count(Type::ScorerLoad), 1);
}

TEST_F(ScorerTest, LoadsWhenTheCaptionsItWaitedForAreRemoved)
{
    begin();
    live.loadCaptions(QStringLiteral("cap"), 1);
    live.loadScorer(QStringLiteral("eou"));
    live.unloadCaptions(false);
    live.captionDone(QStringLiteral("cap"));
    EXPECT_EQ(live.count(Type::ScorerLoad), 1);
}

TEST_F(ScorerTest, SentenceHeldBackThenCrashThenStopLosesAndRepeatsNothing)
{
    ready();
    record(3, 4);
    live.whileWaiting = [this] {
        live.reply(Type::Sentence, kRate, true, audio(1, 4));
        live.crash();
    };
    score();
    record(1, 4);
    const auto rest = live.finishSession();
    ASSERT_EQ(sentences.size(), 1);
    ASSERT_EQ(rest.size(), 1);
    EXPECT_EQ(rest[0].pcm, audio(3, 4));
    QCoreApplication::processEvents();
    EXPECT_EQ(sentences.size(), 1);
}

TEST_F(ScorerTest, SentenceHeldBackIsNotRecordedAgainAfterACrash)
{
    ready();
    record(3, 4);
    answer(0.5f, [this] { live.reply(Type::Sentence, kRate, true, audio(1, 4)); });
    score();
    live.sent.clear();
    live.crash();                                   // 还没回到事件循环引擎就没了
    EXPECT_EQ(sentences.size(), 1);
    EXPECT_EQ(live.sentAudio(), audio(2, 4));
    live.loadScorer(QStringLiteral("eou"));         // 断句还没装好
    EXPECT_EQ(live.count(Type::ScorerLoad), 0);
}

TEST_F(ScorerTest, MessagesHeldBackDoNotReachTheNextRecording)
{
    ready();
    record(3);
    answer(0.5f, [this] { live.reply(Type::Sentence, kRate, true, audio(1)); });
    score();
    live.finishSession();
    const auto count = sentences.size();
    begin();
    QCoreApplication::processEvents();
    EXPECT_EQ(sentences.size(), count);
}

#ifdef Q_OS_MACOS
// ---- 真的引擎程序和 VAD 模型 ----

class RealLiveSpeechTest : public ::testing::Test {
protected:
    RealLiveSpeechTest()
        : live(QCoreApplication::applicationDirPath() + "/ime_engine", config, [] { return QStringLiteral(TEST_VAD_MODEL); })
    {
        QObject::connect(&live, &LiveSpeech::sentenceReady, [this](const QByteArray& pcm, qint64 end) { sentences.append({ pcm, end }); });
        QObject::connect(&live, &LiveSpeech::errorOccurred, [this](const QString& title, const QString&) { errors << title; });
    }
    void SetUp() override
    {
        if (!QFile::exists(QStringLiteral(TEST_VAD_MODEL))) GTEST_SKIP() << "VAD model not downloaded";
        config.audio.voiceThreshold = 150;   // 合成的声音没有真人那么像，门槛放低
        ASSERT_TRUE(live.ensureDetector(800));
    }
    void feed(const QByteArray& pcm, const std::function<void(int)>& each = {})
    {
        for (qsizetype at = 0; at < pcm.size(); at += 3200) {
            live.acceptAudio(pcm.mid(at, 3200), all.size() / 2, true);
            all += pcm.mid(at, 3200);
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            if (each) each(int(at / 3200));
        }
    }
    // 每句都是原录音里那个位置的原样，先后不乱、不重叠
    void expectInOrder()
    {
        qint64 previous = 0;
        for (const auto& s : sentences) {
            const qint64 begin = s.end - s.pcm.size() / 2;
            EXPECT_GE(begin, previous);
            previous = s.end;
            ASSERT_LE(s.end * 2, all.size());
            const auto* a = reinterpret_cast<const int16_t*>(s.pcm.constData());
            const auto* b = reinterpret_cast<const int16_t*>(all.constData()) + begin;
            int worst = 0;
            for (qsizetype i = 0; i < s.pcm.size() / 2; ++i) worst = std::max(worst, std::abs(a[i] - b[i]));
            EXPECT_LE(worst, 1);
        }
    }
    qint64 total() const
    {
        qint64 n = 0;
        for (const auto& s : sentences) n += s.pcm.size() / 2;
        return n;
    }

    AppConfig config;
    EngineLiveSpeech live;
    QByteArray all;
    QList<LiveSpeech::Sentence> sentences;
    QStringList errors;
};

TEST_F(RealLiveSpeechTest, SentencesComeBackInOrderAtTheirPositions)
{
    feed(audio(1, 0) + voice(2) + audio(1.5, 0) + voice(2) + audio(1.5, 0) + voice(2));
    QElapsedTimer t;
    t.start();
    sentences += live.finishSession();
    EXPECT_LT(t.elapsed(), 2000);
    EXPECT_EQ(sentences.size(), 3);
    expectInOrder();
}

TEST_F(RealLiveSpeechTest, KilledInTheMiddleOfASentenceLosesAndRepeatsNothing)
{
    const qint64 first = live.enginePid();
    feed(audio(1, 0) + voice(2) + audio(1.5, 0) + voice(2) + audio(1.5, 0) + voice(2), [this](int chunk) {
        if (chunk != 55) return;
        const qint64 old = live.enginePid();
        ::kill(pid_t(old), SIGKILL);
        QElapsedTimer t;
        t.start();
        while (live.enginePid() == old && t.elapsed() < 5000) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    });
    sentences += live.finishSession();
    EXPECT_NE(live.enginePid(), first);
    EXPECT_EQ(sentences.size(), 3);
    EXPECT_GE(total(), 6 * kRate * 9 / 10);
    expectInOrder();
    EXPECT_TRUE(errors.isEmpty());
}

TEST_F(RealLiveSpeechTest, FrozenEngineDoesNotHoldUpStopping)
{
    ::kill(pid_t(live.enginePid()), SIGSTOP);
    feed(voice(2));
    QElapsedTimer t;
    t.start();
    sentences += live.finishSession();
    EXPECT_LT(t.elapsed(), EngineLiveSpeech::kFinishWaitMs + 1000);
    ASSERT_EQ(sentences.size(), 1);
    EXPECT_EQ(sentences[0].pcm, all);
}

TEST_F(RealLiveSpeechTest, LengthLimitIsPassedOn)
{
    config.audio.maxSegmentMs = 3000;
    live.reloadDetector(800);
    feed(voice(10));
    sentences += live.finishSession();
    EXPECT_GE(sentences.size(), 3);
    expectInOrder();
}

TEST_F(RealLiveSpeechTest, SilenceLengthIsPassedOn)
{
    live.reloadDetector(2500);
    feed(audio(1, 0) + voice(2) + audio(1.5, 0) + voice(2) + audio(3, 0));
    sentences += live.finishSession();
    EXPECT_EQ(sentences.size(), 1);   // 停顿不够长，不断开
}

TEST_F(RealLiveSpeechTest, UndividedRecordingIsNotSegmented)
{
    live.loadCaptions(QStringLiteral("no such model"), 1);   // 有字幕模型时才会送
    const QByteArray pcm = voice(2) + audio(2, 0);
    live.acceptAudio(pcm, 0, false);
    EXPECT_TRUE(live.hearsSpeech(voice(1)));                 // 等前面的都处理完
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 200) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    EXPECT_TRUE(sentences.isEmpty());
}

TEST_F(RealLiveSpeechTest, TellsSpeechFromSilence)
{
    EXPECT_TRUE(live.hearsSpeech(voice(1)));
    EXPECT_FALSE(live.hearsSpeech(audio(1, 0)));
}

TEST(RealLiveEngine, AnswersAboutTheCompletionModel)
{
    EngineProcess engine(QCoreApplication::applicationDirPath() + "/ime_engine", { QStringLiteral("--live") });
    QList<Message> got;
    QObject::connect(&engine, &EngineProcess::received, [&got](const Message& m) { got << m; });
    engine.start();
    const auto ask = [&](Type type, Type answer) {
        Message m;
        m.type = type;
        m.id = 42;
        m.modelPath = QStringLiteral("/nonexistent");
        got.clear();
        engine.send(m);
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 5000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            for (const Message& r : got) if (r.type == answer) return r;
        }
        ADD_FAILURE() << "no answer";
        return Message{};
    };
    const Message loaded = ask(Type::ScorerLoad, Type::ScorerDone);
    EXPECT_EQ(loaded.type, Type::ScorerDone);
    EXPECT_FALSE(loaded.ok);
    const Message scored = ask(Type::Score, Type::Scored);
    EXPECT_EQ(scored.id, 42u);
    EXPECT_FLOAT_EQ(scored.score, -1.f);
}

// ---- 进程收发：用脚本冒充引擎 ----

class EngineProcessIoTest : public ::testing::Test {
protected:
    QString script(const QByteArray& body)
    {
        const QString path = dir.filePath(QStringLiteral("engine%1.sh").arg(++count));
        QFile f(path);
        EXPECT_TRUE(f.open(QIODevice::WriteOnly));
        f.write("#!/bin/sh\n" + body + "\n");
        f.close();
        f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        return path;
    }
    QString frames(const QByteArray& bytes)
    {
        const QString path = dir.filePath(QStringLiteral("out%1").arg(++count));
        QFile f(path);
        EXPECT_TRUE(f.open(QIODevice::WriteOnly));
        f.write(bytes);
        return path;
    }
    void watch(EngineProcess& engine)
    {
        QObject::connect(&engine, &EngineProcess::received, [this](const Message& m) { events << QString::number(m.id); });
        QObject::connect(&engine, &EngineProcess::gone, [this] { events << QStringLiteral("gone"); });
        QObject::connect(&engine, &EngineProcess::unusable, [this] { events << QStringLiteral("unusable"); });
    }
    void run(int ms, const std::function<bool()>& done = [] { return false; })
    {
        QElapsedTimer t;
        t.start();
        while (!done() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    static QByteArray frame(quint64 id)
    {
        Message m;
        m.type = Type::Pong;
        m.id = id;
        return EngineProtocol::encodeHead(m);
    }

    QTemporaryDir dir;
    int count = 0;
    QStringList events;
};

TEST_F(EngineProcessIoTest, LastWordsArriveBeforeTheExitNotice)
{
    EngineProcess engine(script("cat '" + frames(frame(1) + frame(2)).toUtf8() + "'"), {});
    watch(engine);
    engine.start();
    run(5000, [this] { return events.contains("gone"); });
    EXPECT_EQ(events, (QStringList{ "1", "2", "gone" }));
}

TEST_F(EngineProcessIoTest, UnreadableOutputAndOtherVersionsAreRefused)
{
    EngineProcess garbage(script("cat '" + frames(QByteArray(64, char(0xff))).toUtf8() + "'; exec sleep 30"), {});
    watch(garbage);
    garbage.start();
    run(5000, [this] { return !events.isEmpty(); });
    EXPECT_EQ(events, QStringList{ "gone" });
    EXPECT_EQ(garbage.pid(), 0);

    events.clear();
    QByteArray other = frame(1);
    other[EngineProtocol::kHeaderBytes + 1] = char(EngineProtocol::kVersion + 1);
    EngineProcess newer(script("cat '" + frames(other).toUtf8() + "'; exec sleep 30"), {});
    watch(newer);
    newer.start();
    run(5000, [this] { return !events.isEmpty(); });
    EXPECT_EQ(events, QStringList{ "unusable" });
}

TEST_F(EngineProcessIoTest, NothingComesFromAReplacedProcess)
{
    // 第一次只发半帧，换掉之后再启动的那个发完整的
    const QByteArray flag = dir.filePath("second").toUtf8();
    const QByteArray half = frames(frame(1).left(20)).toUtf8(), whole = frames(frame(2)).toUtf8();
    EngineProcess engine(script("if [ -e '" + flag + "' ]; then cat '" + whole + "'; else touch '" + flag + "'; cat '" + half
                                + "'; fi; exec sleep 30"), {});
    watch(engine);
    engine.start();
    run(5000, [&] { return QFile::exists(flag); });
    run(200);
    engine.kill();
    engine.start();
    run(5000, [this] { return !events.isEmpty(); });
    run(100);
    EXPECT_EQ(events, QStringList{ "2" });
}
#endif

}
