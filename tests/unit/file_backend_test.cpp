#include <gtest/gtest.h>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>

#include "config/AppConfig.h"
#include "services/TextPolishService.h"
#include "services/TranscriptionService.h"
#include "../support/pump_until.h"

// 文件转录途中改识别方式：一个文件从头到尾用开始时的那种。识别器和网络用假实现，服务本身是真代码
namespace {

class CountingRecognizer : public ISherpaRecognizer {
public:
    bool reloadModel(const AppConfig&) override { return false; }
    void loadModelAsync(const AppConfig&, bool) override {}
    bool isModelLoaded() const override { return true; }
    void pauseIdleTimer() override {}
    void resumeIdleTimer() override {}
    bool supportsUtteranceHotwords() const override { return false; }
    void transcribeAsync(const QByteArray&, int, std::optional<QString>) override {
        ++submitted;
        emit utteranceTranscribed(true, text, {}, {});
    }
    QString text = "local";
    int submitted = 0;
};

class CannedReply : public QNetworkReply {
public:
    CannedReply(const QNetworkRequest& request, QByteArray body) : m_body(std::move(body)) {
        setRequest(request);
        setUrl(request.url());
        open(QIODevice::ReadOnly);
        QTimer::singleShot(0, this, [this]() { setFinished(true); emit finished(); });
    }
    void abort() override {}
    qint64 bytesAvailable() const override { return m_body.size() + QNetworkReply::bytesAvailable(); }

protected:
    qint64 readData(char* data, qint64 maxSize) override {
        const qint64 n = std::min<qint64>(maxSize, m_body.size());
        std::copy_n(m_body.constData(), n, data);
        m_body.remove(0, n);
        return n;
    }

private:
    QByteArray m_body;
};

class RecordingNetwork : public QNetworkAccessManager {
public:
    QStringList hosts;

protected:
    QNetworkReply* createRequest(Operation, const QNetworkRequest& request, QIODevice*) override {
        hosts << request.url().host();
        return new CannedReply(request, R"({"text":"cloud"})");
    }
};

const QString kGroqHost = QStringLiteral("api.groq.com");

class FileBackendTest : public ::testing::Test {
protected:
    void SetUp() override {
        config.sherpa.languageModel = "English";
        config.groqKey = "k";
        config.gladiaKey = "k";
        config.geminiKey = "k";
        config.polish.enableAiEnhancement = false;
        config.polish.translateEnabled = false;
        QObject::connect(&service, &TranscriptionService::fileSegmentFinished,
                         [this](bool ok, const QString& raw, const QString&, const QString& error) {
                             file << (ok ? raw : "<" + error + ">");
                         });
        QObject::connect(&service, &ITranscription::transcriptionFinished,
                         [this](bool ok, const QString& raw, const QString&, const QString& error) {
                             dictated << (ok ? raw : "<" + error + ">");
                         });
    }

    void startFile() {
        service.setFileMode(true);
        service.setFileRecognition(config.backend, config.sherpa.languageModel);
    }
    // 声道填 2 跳过音量归一化，本地识别的提交就是同步的
    void transcribe(QStringList& results) {
        const int before = results.size();
        service.transcribe(QByteArray(320, 1), 16000, 2, 16);
        ASSERT_TRUE(pumpUntil([&] { return results.size() == before + 1; }, 5000, 0));
    }

    AppConfig config;
    RecordingNetwork network;
    CountingRecognizer recognizer;
    TextPolishService polish{ &network };
    TranscriptionService service{ &network, &recognizer, &polish, nullptr, config };
    QStringList file, dictated;
};

}

TEST_F(FileBackendTest, LocalFileIsNotSentToTheCloudHalfway) {
    config.backend = AsrBackendKind::Sherpa;
    startFile();
    transcribe(file);
    config.backend = AsrBackendKind::Groq;
    transcribe(file);
    EXPECT_EQ(file, (QStringList{ "local", "local" }));
    EXPECT_TRUE(network.hosts.isEmpty());

    // 下一个文件才按新设置
    startFile();
    transcribe(file);
    EXPECT_EQ(file.last(), "cloud");
    EXPECT_EQ(recognizer.submitted, 2);
}

// 改回本地时装着的未必是所选的模型：没检查过，不能拿它接着转
TEST_F(FileBackendTest, CloudFileIsNotFinishedByTheLocalModel) {
    config.backend = AsrBackendKind::Groq;
    startFile();
    transcribe(file);
    config.backend = AsrBackendKind::Sherpa;
    transcribe(file);
    EXPECT_EQ(file, (QStringList{ "cloud", "cloud" }));
    EXPECT_EQ(network.hosts, (QStringList{ kGroqHost, kGroqHost }));
    EXPECT_EQ(recognizer.submitted, 0);

    startFile();
    transcribe(file);
    EXPECT_EQ(file.last(), "local");
    EXPECT_EQ(network.hosts.size(), 2);
}

// 只看发给了谁：假网络的回复不是 Gladia、Gemini 的格式，这两家的结果是失败
TEST_F(FileBackendTest, CloudFileStaysWithTheSameService) {
    const QList<QPair<AsrBackendKind, QString>> services{
        { AsrBackendKind::Groq, kGroqHost },
        { AsrBackendKind::Gladia, "api.gladia.io" },
        { AsrBackendKind::Gemini, "generativelanguage.googleapis.com" },
    };
    for (const auto& [started, host] : services) {
        for (const auto& [switchedTo, otherHost] : services) {
            network.hosts.clear();
            config.backend = started;
            startFile();
            config.backend = switchedTo;
            transcribe(file);
            EXPECT_EQ(network.hosts, QStringList{ host });
        }
    }
    EXPECT_EQ(recognizer.submitted, 0);
}

// 听写每句都按当时的设置，不受上一个文件影响
TEST_F(FileBackendTest, DictationFollowsTheSettings) {
    config.backend = AsrBackendKind::Groq;
    startFile();
    transcribe(file);
    service.setFileMode(false);

    config.backend = AsrBackendKind::Sherpa;
    transcribe(dictated);
    config.backend = AsrBackendKind::Groq;
    transcribe(dictated);
    EXPECT_EQ(dictated, (QStringList{ "local", "cloud" }));
}

// 识别为空时用实时字幕顶上只给听写用，能不能顶也看听写自己的识别方式（Gemini 不行）
TEST_F(FileBackendTest, StreamFallbackIgnoresTheFileBackend) {
    int asked = 0;
    service.setStreamTextProvider([&asked] {
        ++asked;
        return [] { return QStringLiteral("caption text"); };
    });
    recognizer.text.clear();

    config.backend = AsrBackendKind::Sherpa;
    startFile();
    transcribe(file);
    EXPECT_EQ(asked, 0);
    EXPECT_EQ(file, QStringList{ "" });

    config.backend = AsrBackendKind::Gemini;
    startFile();
    service.setFileMode(false);
    config.backend = AsrBackendKind::Sherpa;
    transcribe(dictated);
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(dictated, QStringList{ "caption text" });
}
