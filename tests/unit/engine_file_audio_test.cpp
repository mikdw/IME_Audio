#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <csignal>
#include <functional>

#include "engine/EngineFileAudio.h"
#include "synthetic_voice.h"

using EngineProtocol::Message;
using EngineProtocol::Type;
using Stage = FileAudio::Stage;

namespace {

class FakeFile : public EngineFileAudio {
public:
    FakeFile() : EngineFileAudio(QStringLiteral("engine"), true) {}

    QList<Message> sent;
    int starts = 0;
    int kills = 0;
    bool unusable = false;

    using EngineFileAudio::onMessage;
    void crash() { onEngineGone(QStringLiteral("test")); }
    void ticks(int n) { for (int i = 0; i < n; ++i) tick(); }
    void progress(Stage stage, int done = 0, int total = 0)
    {
        Message m;
        m.type = Type::FileProgress;
        m.stage = int(stage);
        m.done = done;
        m.total = total;
        onMessage(m);
    }
    void segment(qint64 begin, qint64 end)
    {
        Message m;
        m.type = Type::FileSegment;
        m.begin = begin;
        m.position = end;
        m.audio = audio(0.1);
        onMessage(m);
    }
    void reply(Type type, const QString& error = {})
    {
        Message m;
        m.type = type;
        m.error = error;
        onMessage(m);
    }

protected:
    void startEngine() override
    {
        ++starts;
        if (unusable) onEngineUnusable(QStringLiteral("test"));
    }
    void send(const Message& message) override { sent.append(message); }
    void killEngine() override { ++kills; }
};

struct Watch {
    explicit Watch(FileAudio& file)
    {
        QObject::connect(&file, &FileAudio::finished, [this](const QList<FileAudio::Segment>& s, const QString& e) {
            ++finished;
            segments = s;
            error = e;
        });
        QObject::connect(&file, &FileAudio::vocalsReady, [this](const QString& path) { vocals << path; });
        QObject::connect(&file, &FileAudio::progressed, [this](Stage stage, int done, int) {
            if (done > 0) moved << stage;
            if (stages.isEmpty() || stages.last() != stage) stages << stage;
        });
    }
    int finished = 0;
    QList<FileAudio::Segment> segments;
    QString error;
    QStringList vocals;
    QList<Stage> stages;
    QList<Stage> moved;   // 报过“前进了”的阶段：长任务靠它不被当成卡死
};

class EngineFileAudioTest : public ::testing::Test {
protected:
    EngineFileAudioTest() : watch(file)
    {
        job.path = QStringLiteral("a.mp4");
        job.separate = true;
        job.vocalsPath = QStringLiteral("vocals.wav");
        file.start(job);
    }
    FileAudio::Job job;
    FakeFile file;
    Watch watch;
};

TEST_F(EngineFileAudioTest, SegmentsArriveTogetherAndTheEngineGoesAway)
{
    ASSERT_EQ(file.sent.size(), 1);
    EXPECT_EQ(file.sent[0].path, job.path);
    EXPECT_TRUE(file.sent[0].separate);
    file.segment(100, 200);
    file.segment(300, 400);
    EXPECT_EQ(watch.finished, 0);
    file.reply(Type::FileDone);
    EXPECT_EQ(watch.finished, 1);
    ASSERT_EQ(watch.segments.size(), 2);
    EXPECT_EQ(watch.segments[1].begin, 300);
    EXPECT_EQ(watch.segments[1].end, 400);
    EXPECT_EQ(file.kills, 1);
}

TEST_F(EngineFileAudioTest, ErrorsFromTheEngineAreNotRetried)
{
    file.reply(Type::FileDone, QStringLiteral("坏文件"));
    EXPECT_EQ(watch.error, QStringLiteral("坏文件"));
    EXPECT_EQ(file.starts, 1);
}

TEST_F(EngineFileAudioTest, OneCrashStartsOverWithoutRepeatingSegments)
{
    file.progress(Stage::Segmenting);
    file.segment(100, 200);
    file.crash();
    EXPECT_EQ(file.starts, 2);
    EXPECT_TRUE(file.sent.last().separate);
    file.segment(100, 200);
    file.segment(300, 400);
    file.reply(Type::FileDone);
    EXPECT_EQ(watch.segments.size(), 2);
    EXPECT_TRUE(watch.error.isEmpty());
}

TEST_F(EngineFileAudioTest, SeparatedVocalsAreKeptAfterACrash)
{
    file.reply(Type::FileVocals);
    EXPECT_EQ(watch.vocals, QStringList{ job.vocalsPath });
    file.crash();
    EXPECT_FALSE(file.sent.last().separate);
    EXPECT_EQ(file.sent.last().path, job.vocalsPath);
    file.reply(Type::FileDone);
    EXPECT_EQ(watch.vocals.size(), 1);
}

TEST_F(EngineFileAudioTest, TwoCrashesFailTheFileAndSayWhere)
{
    const std::pair<Stage, QString> cases[] = {
        { Stage::Decoding, QStringLiteral("解码") },
        { Stage::Separating, QStringLiteral("分离人声") },
        { Stage::Segmenting, QStringLiteral("VAD") },
    };
    int round = 0;
    for (const auto& [stage, word] : cases) {
        if (round++) file.start(job);
        file.progress(stage);
        file.crash();
        EXPECT_EQ(watch.finished, round - 1);
        file.progress(stage);
        file.crash();
        EXPECT_EQ(watch.finished, round);
        EXPECT_TRUE(watch.error.contains(word)) << qPrintable(watch.error);
        EXPECT_TRUE(watch.segments.isEmpty());
    }
    EXPECT_EQ(file.starts, 6);
}

TEST_F(EngineFileAudioTest, StuckEngineIsReplacedOnce)
{
    file.progress(Stage::Separating, 3, 10);
    file.ticks(EngineFileAudio::kStallLimitSec - 1);
    file.progress(Stage::Separating, 4, 10);        // 有进展就重新计时
    file.ticks(EngineFileAudio::kStallLimitSec - 1);
    EXPECT_EQ(file.starts, 1);
    file.ticks(1);
    EXPECT_EQ(file.starts, 2);
    EXPECT_EQ(file.kills, 1);
    file.progress(Stage::Separating, 4, 10);
    file.ticks(EngineFileAudio::kStallLimitSec);
    EXPECT_EQ(watch.finished, 1);
}

TEST_F(EngineFileAudioTest, OpeningAFileMayTakeLongerButNotForever)
{
    file.progress(Stage::Decoding);
    file.ticks(EngineFileAudio::kOpenLimitSec - 1);
    EXPECT_EQ(watch.finished, 0);
    file.ticks(1);
    EXPECT_EQ(watch.finished, 1);
    EXPECT_EQ(file.starts, 1);
    EXPECT_TRUE(watch.error.contains(QStringLiteral("超时")));
}

TEST_F(EngineFileAudioTest, EngineThatNeverStartsWorkingIsNotBlamedOnTheFile)
{
    file.ticks(EngineFileAudio::kStartLimitSec);
    EXPECT_EQ(file.starts, 2);
    file.crash();
    EXPECT_EQ(watch.finished, 1);
    EXPECT_TRUE(watch.error.contains(QStringLiteral("引擎程序"))) << qPrintable(watch.error);
}

TEST_F(EngineFileAudioTest, CancelStopsAtOnceAndAnswersLater)
{
    file.segment(1, 2);
    file.cancel();
    EXPECT_EQ(file.kills, 1);
    EXPECT_EQ(watch.finished, 0);
    file.reply(Type::FileDone);                     // 停下之后来的不算
    file.crash();
    file.cancel();
    QCoreApplication::processEvents();
    EXPECT_EQ(watch.finished, 1);
    EXPECT_FALSE(watch.error.isEmpty());
    EXPECT_TRUE(watch.segments.isEmpty());
    EXPECT_EQ(file.starts, 1);
}

TEST_F(EngineFileAudioTest, MissingEngineIsReported)
{
    file.reply(Type::FileDone);
    file.unusable = true;
    file.start(job);
    EXPECT_EQ(watch.finished, 2);
    EXPECT_FALSE(watch.error.isEmpty());
    EXPECT_EQ(file.sent.size(), 1);
}

#ifdef Q_OS_MACOS
// ---- 真的引擎程序 ----

void put(QByteArray& b, quint32 v, int bytes) { for (int i = 0; i < bytes; ++i) b += char(v >> (8 * i)); }

QByteArray wav(const QByteArray& pcm)
{
    QByteArray b = "RIFF";
    put(b, quint32(36 + pcm.size()), 4);
    b += "WAVEfmt ";
    put(b, 16, 4); put(b, 1, 2); put(b, 1, 2); put(b, kRate, 4); put(b, kRate * 2, 4); put(b, 2, 2); put(b, 16, 2);
    b += "data";
    put(b, quint32(pcm.size()), 4);
    return b + pcm;
}

// 原样输出的人声分离模型：输入格式与真的一样，不用下载几十兆
QByteArray identityModel()
{
    const auto varint = [](quint64 v) {
        QByteArray b;
        do { b += char((v & 0x7f) | (v > 0x7f ? 0x80 : 0)); v >>= 7; } while (v);
        return b;
    };
    const auto num = [&](int field, quint64 v) { return varint(quint64(field) << 3) + varint(v); };
    const auto sub = [&](int field, const QByteArray& v) { return varint(quint64(field) << 3 | 2) + varint(quint64(v.size())) + v; };
    QByteArray dims;
    for (int d : { 1, 4, 3072, 256 }) dims += sub(1, num(1, quint64(d)));
    const QByteArray type = sub(2, sub(1, num(1, 1) + sub(2, dims)));
    const QByteArray graph = sub(1, sub(1, "in") + sub(2, "out") + sub(4, "Identity")) + sub(2, "g")
        + sub(11, sub(1, "in") + type) + sub(12, sub(1, "out") + type);
    return num(1, 8) + sub(7, graph) + sub(8, num(2, 13));
}

class RealFileAudioTest : public ::testing::Test {
protected:
    RealFileAudioTest() : file(QCoreApplication::applicationDirPath() + "/ime_engine", true), watch(file) {}
    void SetUp() override
    {
        if (!QFile::exists(QStringLiteral(TEST_VAD_MODEL))) GTEST_SKIP() << "VAD model not downloaded";
        job.vadPath = QStringLiteral(TEST_VAD_MODEL);
        job.voiceThreshold = 150;
        job.path = write("talk.wav", wav(talk));
    }
    QString write(const QString& name, const QByteArray& bytes)
    {
        const QString path = dir.filePath(name);
        QFile f(path);
        EXPECT_TRUE(f.open(QIODevice::WriteOnly));
        f.write(bytes);
        return path;
    }
    void run(int ms = 60000)
    {
        const int before = watch.finished;
        file.start(job);
        until([&] { return watch.finished > before; }, ms);
        ASSERT_EQ(watch.finished, before + 1);
    }
    static bool until(const std::function<bool()>& done, int ms)
    {
        QElapsedTimer t;
        t.start();
        while (!done() && t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        return done();
    }
    void expectThreeSentences()
    {
        EXPECT_TRUE(watch.error.isEmpty()) << qPrintable(watch.error);
        ASSERT_EQ(watch.segments.size(), 3);
        for (int i = 0; i < 3; ++i) {
            const auto& s = watch.segments[i];
            EXPECT_NEAR(double(s.begin) / kRate, 1 + 3.5 * i, 0.4);
            EXPECT_NEAR(double(s.end) / kRate, 3 + 3.5 * i, 0.6);
            EXPECT_GE(s.pcm.size() / 2, s.end - s.begin);
        }
    }

    const QByteArray talk = audio(1, 0) + voice(2) + audio(1.5, 0) + voice(2) + audio(1.5, 0) + voice(2) + audio(1, 0);
    QTemporaryDir dir;
    FileAudio::Job job;
    EngineFileAudio file;
    Watch watch;
};

TEST_F(RealFileAudioTest, CutsAFileIntoSentencesAndExits)
{
    run();
    expectThreeSentences();
    EXPECT_EQ(watch.stages, (QList<Stage>{ Stage::Decoding, Stage::Segmenting }));
    EXPECT_EQ(file.enginePid(), 0);
}

TEST_F(RealFileAudioTest, DecodedAudioCanBeHandedOver)
{
    job.path.clear();
    job.pcm = talk;
    run();
    expectThreeSentences();
}

TEST_F(RealFileAudioTest, SeparatesVocalsFirst)
{
    job.separate = true;
    job.modelPath = write("uvr.onnx", identityModel());
    job.vocalsPath = dir.filePath("vocals.wav");
    run();
    EXPECT_TRUE(watch.error.isEmpty()) << qPrintable(watch.error);
    EXPECT_GE(watch.segments.size(), 2);   // 转过一次采样率，合成的声音不一定句句都认得出
    EXPECT_EQ(watch.vocals, QStringList{ job.vocalsPath });
    EXPECT_GT(QFile(job.vocalsPath).size(), 44100 * 4 * 10);
    EXPECT_GE(watch.moved.count(Stage::Decoding), 2);       // 原文件和人声各解码一次
    EXPECT_GE(watch.moved.count(Stage::Separating), 1);
    EXPECT_GE(watch.moved.count(Stage::Segmenting), 1);
}

TEST_F(RealFileAudioTest, BadFilesFailAndTheNextOneStillWorks)
{
    QByteArray noise(200000, 0);
    quint32 seed = 7;
    for (char& c : noise) c = char((seed = seed * 1664525 + 1013904223) >> 24);
    const QString good = job.path;
    const QByteArray mp4 = QByteArray::fromHex("0000001866747970") + "mp42" + QByteArray(4, 0) + "mp42isom";
    for (const auto& [name, bytes] : { std::pair<QString, QByteArray>{ "empty.mp3", {} }, { "noise.mp3", noise },
                                       { "noise.mp4", mp4 + noise }, { "head.wav", wav(talk).left(20) } }) {
        job.path = write(name, bytes);
        run();
        EXPECT_TRUE(!watch.error.isEmpty() || watch.segments.isEmpty()) << qPrintable(name);
    }
    job.path = dir.filePath("missing.wav");
    run();
    EXPECT_FALSE(watch.error.isEmpty());
    job.path = good;
    run();
    expectThreeSentences();
}

TEST_F(RealFileAudioTest, BrokenModelsFailTheFileOnly)
{
    const QByteArray garbage(5000, 'x');
    for (const QByteArray& bytes : { QByteArray(), garbage, identityModel().left(60) }) {
        job.separate = true;
        job.modelPath = write("uvr.onnx", bytes);
        job.vocalsPath = dir.filePath("vocals.wav");
        run();
        EXPECT_FALSE(watch.error.isEmpty());
        job.separate = false;
        job.vadPath = write("vad.onnx", bytes);
        run();
        EXPECT_FALSE(watch.error.isEmpty());
        job.vadPath = QStringLiteral(TEST_VAD_MODEL);
    }
    run();
    expectThreeSentences();
}

TEST_F(RealFileAudioTest, KilledOnceStillGivesEverythingExactlyOnce)
{
    file.start(job);
    ASSERT_TRUE(until([&] { return file.enginePid() > 0; }, 5000));
    ::kill(pid_t(file.enginePid()), SIGKILL);
    ASSERT_TRUE(until([&] { return watch.finished > 0; }, 60000));
    expectThreeSentences();
}

TEST_F(RealFileAudioTest, CancelEndsTheProcess)
{
    file.start(job);
    ASSERT_TRUE(until([&] { return file.enginePid() > 0; }, 5000));
    const pid_t pid = pid_t(file.enginePid());
    file.cancel();
    EXPECT_TRUE(until([&] { return watch.finished > 0 && ::kill(pid, 0) != 0; }, 3000));
    EXPECT_TRUE(watch.segments.isEmpty());
}
#endif

}
