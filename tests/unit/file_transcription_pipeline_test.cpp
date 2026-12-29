#include <gtest/gtest.h>

#include <QNetworkAccessManager>

#include "services/FileTranscriptionPipeline.h"
#include "pump_until.h"
#include "services/TextPolishService.h"
#include "services/TranscriptionService.h"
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

class FileTranscriptionPipelineTest : public ::testing::Test {
protected:
    FileTranscriptionPipelineTest()
        : polish(&nam), transcription(&nam, &recognizer, &polish, nullptr, config), pipeline(&nam, &transcription, &recognizer, audio)
    {
        QObject::connect(&pipeline, &FileTranscriptionPipeline::segmentReady,
                         [this](int, const SubtitleCue& cue, const QString&) { cues << cue; });
        QObject::connect(&pipeline, &FileTranscriptionPipeline::fileFinished,
                         [this](int, FileTranscriptionPipeline::Outcome o, const QString& e) { outcomes << o; error = e; });
        transcription.setFileMode(true);
        startFile();
    }
    void startFile()
    {
        FileTranscriptionPipeline::Job job;
        job.row = 0;
        job.path = QStringLiteral("a.wav");
        job.config = config;
        ASSERT_TRUE(pipeline.start(job));
    }
    using Outcome = FileTranscriptionPipeline::Outcome;

    AppConfig config;
    QNetworkAccessManager nam;
    FakeLocal recognizer;
    TextPolishService polish;
    TranscriptionService transcription;
    FakeAudio* audio = new FakeAudio;
    FileTranscriptionPipeline pipeline;
    QList<SubtitleCue> cues;
    QList<Outcome> outcomes;
    QString error;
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

}
