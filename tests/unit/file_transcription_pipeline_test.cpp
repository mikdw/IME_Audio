#include <gtest/gtest.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>

#include "services/FileTranscriptionPipeline.h"
#include "pump_until.h"
#include "services/TextPolishService.h"
#include "services/TranscriptionService.h"
#include "services/TranslationService.h"
#include "translation/ITranslationBackend.h"
#include "services/media/SeparationModelManager.h"
#include "services/interfaces/local_recognizer.h"

namespace {

class FakeAudio : public FileAudio {
public:
    bool canDecode() const override { return true; }
    void start(const Job& job) override { jobs << job; }
    void cancel() override { ++cancels; }
    void deliver(int count, const QString& error = {})
    {
        QList<Segment> segments;
        for (int i = 0; i < count; ++i) segments.append({ QByteArray(3200, char(i)), 16000 * i, 16000 * i + 8000 });
        emit finished(segments, error);
    }
    QList<Job> jobs;
    int cancels = 0;
};

class FakeLocal : public LocalRecognizer {
public:
    bool reloadModel(const AppConfig&) override { return false; }
    void loadModelAsync(const AppConfig&, bool) override {}
    bool isModelLoaded() const override { return true; }
    void pauseIdleTimer() override {}
    void resumeIdleTimer() override {}
    void transcribeAsync(const QByteArray&, int, std::optional<QString>) override { ++asked; }
    bool supportsUtteranceHotwords() const override { return false; }
    void unloadModel() override {}
    QStringList loadedRepoIds() const override { return {}; }
    bool isBusy() const override { return false; }
    int pendingCount() const override { return 0; }

    void hear(const QString& text) { answer(true, text, {}); }
    void fail(const QString& error) { answer(false, {}, error); }
    void answer(bool ok, const QString& text, const QString& error)
    {
        ++answered;
        ASSERT_TRUE(pumpUntil([this] { return asked == answered; }, 5000, 0));   // 音量归一化在后台做，送来得晚一点
        emit utteranceTranscribed(ok, text, error, {});
    }
    int answered = 0;
    int asked = 0;
};

class FakeTranslator : public ITranslationBackend {
public:
    void translate(qint64 id, const QString& text, const QString&, const QString&) override
    {
        asked << text;
        emit translated(id, true, QStringLiteral("译") + text, {});
    }
    bool isAvailable(const QString&, const QString&) const override { return true; }
    QStringList asked;
};

class FileTranscriptionPipelineTest : public ::testing::Test {
protected:
    FileTranscriptionPipelineTest()
        : polish(&nam), transcription(&nam, &recognizer, &polish, &translation, config), pipeline(&nam, &transcription, &recognizer, audio)
    {
        QObject::connect(&pipeline, &FileTranscriptionPipeline::segmentReady,
                         [this](int, const SubtitleCue& cue, const QString&) { cues << cue; });
        QObject::connect(&pipeline, &FileTranscriptionPipeline::fileFinished,
                         [this](int, FileTranscriptionPipeline::Outcome o, const QString& e) { outcomes << o; error = e; });
        QObject::connect(&pipeline, &FileTranscriptionPipeline::translationReady,
                         [this](quint64, int cue, const QString&, const QString& text) { translations[cue] = text; });
        QObject::connect(&pipeline, &FileTranscriptionPipeline::vocalsReady,
                         [this](int, const QString& path) { vocals << path; });
        transcription.setFileMode(true);
        startFile();
    }
    void startFile(bool separate = false)
    {
        FileTranscriptionPipeline::Job job;
        job.row = 0;
        job.path = QStringLiteral("a.wav");
        job.config = config;
        job.separateVocals = separate;
        ASSERT_TRUE(pipeline.start(job));
    }
    using Outcome = FileTranscriptionPipeline::Outcome;

    AppConfig config;
    QNetworkAccessManager nam;
    FakeLocal recognizer;
    TextPolishService polish;
    FakeTranslator translator;
    TranslationService translation{ &translator };
    TranscriptionService transcription;
    FakeAudio* audio = new FakeAudio;
    FileTranscriptionPipeline pipeline;
    QList<SubtitleCue> cues;
    QList<Outcome> outcomes;
    QString error;
    QHash<int, QString> translations;
    QStringList vocals;
};

TEST_F(FileTranscriptionPipelineTest, SkippedSegmentIsMarkedAndTheRestContinues)
{
    audio->deliver(3);
    recognizer.hear(QStringLiteral("one"));
    recognizer.fail(LocalRecognizer::skippedError());
    recognizer.hear(QStringLiteral("three"));
    ASSERT_TRUE(pumpUntil([this] { return !outcomes.isEmpty(); }, 5000, 0));
    EXPECT_EQ(outcomes, QList<Outcome>{ Outcome::Done });
    ASSERT_EQ(cues.size(), 3);
    EXPECT_EQ(cues[1].startMs, 1000);
    EXPECT_EQ(cues[1].endMs, 1500);
    EXPECT_EQ(cues[1].text, QStringLiteral("[Not recognized]"));
    EXPECT_EQ(cues[2].startMs, 2000);
}

TEST_F(FileTranscriptionPipelineTest, NothingRecognizedAtAllIsAFailure)
{
    audio->deliver(2);
    recognizer.fail(LocalRecognizer::skippedError());
    recognizer.fail(LocalRecognizer::skippedError());
    EXPECT_EQ(outcomes, QList<Outcome>{ Outcome::Failed });
    EXPECT_EQ(error, LocalRecognizer::skippedError());
}

TEST_F(FileTranscriptionPipelineTest, OtherErrorsStillStopTheFile)
{
    audio->deliver(2);
    recognizer.fail(QStringLiteral("boom"));
    EXPECT_EQ(outcomes, QList<Outcome>{ Outcome::Failed });
    EXPECT_EQ(recognizer.asked, 1);
}

TEST_F(FileTranscriptionPipelineTest, AudioErrorsAndSilenceEndTheFile)
{
    audio->deliver(0, QStringLiteral("坏文件"));
    EXPECT_EQ(outcomes, QList<Outcome>{ Outcome::Failed });
    EXPECT_EQ(error, QStringLiteral("坏文件"));
    startFile();
    audio->deliver(0);
    EXPECT_EQ(outcomes.last(), Outcome::NoSpeech);
}

TEST_F(FileTranscriptionPipelineTest, CancelWhilePreparingWaitsForItToStop)
{
    pipeline.cancel();
    EXPECT_EQ(audio->cancels, 1);
    EXPECT_TRUE(outcomes.isEmpty());
    audio->deliver(0, QStringLiteral("已取消"));
    EXPECT_EQ(outcomes, QList<Outcome>{ Outcome::Cancelled });
}

TEST_F(FileTranscriptionPipelineTest, TranslationsStayWithTheirLinesPastASkippedOne)
{
    config.polish.engine = AiEngine::Local;
    config.polish.translateEnabled = true;
    config.polish.targetLang = QStringLiteral("中文");
    config.sherpa.languageModel = "English";
    audio->deliver(3);
    recognizer.hear(QStringLiteral("one"));
    recognizer.fail(LocalRecognizer::skippedError());
    recognizer.hear(QStringLiteral("three"));
    ASSERT_TRUE(pumpUntil([this] { return !outcomes.isEmpty(); }, 5000, 0));
    EXPECT_EQ(translator.asked, (QStringList{ "one", "three" }));
    EXPECT_EQ(translations.value(0), QStringLiteral("译one"));
    EXPECT_FALSE(translations.contains(1));
    EXPECT_EQ(translations.value(2), QStringLiteral("译three"));
}

TEST_F(FileTranscriptionPipelineTest, CancelWhileRecognizingEndsAfterTheCurrentSegment)
{
    audio->deliver(2);
    pipeline.cancel();
    recognizer.hear(QStringLiteral("one"));
    ASSERT_TRUE(pumpUntil([this] { return !outcomes.isEmpty(); }, 5000, 0));
    EXPECT_EQ(outcomes, QList<Outcome>{ Outcome::Cancelled });
    EXPECT_TRUE(cues.isEmpty());
    EXPECT_EQ(recognizer.asked, 1);
}

// 人声文件：写完整的交给界面，没写完的删掉
class SeparatedFileTest : public FileTranscriptionPipelineTest {
protected:
    void SetUp() override
    {
        audio->deliver(0);
        outcomes.clear();
        audio->jobs.clear();
        // 只看大小，占个位即可，不用真的模型
        model.setFileName(SeparationModelManager::modelPath());
        if (model.exists()) GTEST_SKIP() << "a real model is in the way";   // 只有 macOS 上数据目录是临时的
        QDir().mkpath(QFileInfo(model).absolutePath());
        ASSERT_TRUE(model.open(QIODevice::WriteOnly));
        ASSERT_TRUE(model.resize(66762490));
        model.close();
        placed = true;
        startFile(true);
        ASSERT_TRUE(pumpUntil([this] { return !audio->jobs.isEmpty(); }, 5000, 0));
        path = audio->jobs[0].vocalsPath;
        QFile f(path);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    }
    void TearDown() override { if (placed) model.remove(); }
    QFile model;
    bool placed = false;
    QString path;
};

TEST_F(SeparatedFileTest, FinishedVocalsAreHandedOverEvenIfLaterStepsFail)
{
    EXPECT_TRUE(audio->jobs[0].separate);
    emit audio->vocalsReady(path);
    audio->deliver(0, QStringLiteral("boom"));
    EXPECT_EQ(vocals, QStringList{ path });
    EXPECT_TRUE(QFile::exists(path));
    EXPECT_EQ(outcomes, QList<Outcome>{ Outcome::Failed });
}

TEST_F(SeparatedFileTest, UnfinishedVocalsAreDeleted)
{
    audio->deliver(0, QStringLiteral("boom"));
    EXPECT_TRUE(vocals.isEmpty());
    EXPECT_FALSE(QFile::exists(path));
}

TEST_F(SeparatedFileTest, CancelledFileLeavesNothingBehind)
{
    emit audio->vocalsReady(path);
    pipeline.cancel();
    audio->deliver(0, QStringLiteral("已取消"));
    EXPECT_TRUE(vocals.isEmpty());
    EXPECT_FALSE(QFile::exists(path));
}

}
