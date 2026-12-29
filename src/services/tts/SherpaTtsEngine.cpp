#include "SherpaTtsEngine.h"

#ifdef IMEAUDIO_SHERPA_HAS_TTS   // 由 cmake/SherpaOnnx.cmake 按所用的包定义
#include "TtsVoiceFiles.h"
#include "c-api.h"
#include "sherpa/ModelLoadCheck.h"
#include "utils/Background.h"
#include "utils/Logger.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QThread>

#include <functional>

namespace {
using ChunkHandler = std::function<bool(const float*, int32_t)>;

int32_t onChunk(const float* samples, int32_t n, float, void* arg)
{
    return (*static_cast<ChunkHandler*>(arg))(samples, n) ? 1 : 0;
}
}

bool SherpaTtsEngine::isSupported() { return true; }

SherpaTtsEngine::SherpaTtsEngine(QObject* parent) : QObject(parent)
{
    m_pool.setMaxThreadCount(1);
}

SherpaTtsEngine::~SherpaTtsEngine()
{
    cancel();
    m_pool.waitForDone();
    unload();
}

void SherpaTtsEngine::synthesize(const Request& request)
{
    const quint64 generation = m_generation.load();
    Background::post("speak", m_pool, [this, request, generation]() { run(request, generation); },
                     [this, tag = request.tag]() { emit failed(tag, QStringLiteral("合成时程序内部出错")); });
}

void SherpaTtsEngine::cancel()
{
    ++m_generation;
}

void SherpaTtsEngine::releaseModel()
{
    Background::post("release voice", m_pool, [this]() { unload(); });
}

void SherpaTtsEngine::unload()
{
    if (m_tts) SherpaOnnxDestroyOfflineTts(m_tts);
    m_tts = nullptr;
    m_loadedDir.clear();
}

SherpaTtsEngine::LoadResult SherpaTtsEngine::load(const QString& modelDir)
{
    if (m_tts && m_loadedDir == modelDir) return LoadResult::Ready;
    unload();

    const TtsVoiceFiles files(modelDir);
    if (const QString bad = files.damaged(); !bad.isEmpty()) {
        LOG_ERROR(QString("TTS voice file missing or damaged: %1 (%2 bytes)").arg(bad).arg(QFileInfo(bad).size()));
        return LoadResult::Damaged;
    }
    const QByteArray model = files.model.toUtf8();
    const QByteArray tokens = files.tokens.toUtf8();
    const QByteArray dataDir = files.espeakDir.toUtf8();
    const QByteArray lexicon = files.lexicon.toUtf8();
    const QByteArray ruleFsts = files.ruleFsts.join(QLatin1Char(',')).toUtf8();

    SherpaOnnxOfflineTtsConfig config{};
    config.model.vits.model = model.constData();
    config.model.vits.tokens = tokens.constData();
    config.model.vits.data_dir = dataDir.constData();
    config.model.vits.lexicon = lexicon.constData();
    config.model.vits.noise_scale = 0.667f;
    config.model.vits.noise_scale_w = 0.8f;
    config.model.vits.length_scale = 1.0f;
    config.model.num_threads = qBound(2, QThread::idealThreadCount() / 2, 4);
    config.model.provider = "cpu";
    config.max_num_sentences = 1;
    config.rule_fsts = ruleFsts.constData();

    // 模型或 .fst 只有一半时它抛异常；返回空而没有异常，是它不接受这份配置，不能说成文件坏了
    QString error;
    m_tts = ModelLoadCheck::callGuarded(error, &SherpaOnnxCreateOfflineTts, &config);
    if (!m_tts) {
        LOG_ERROR(QString("TTS voice cannot be loaded: %1 (%2 bytes): %3")
                      .arg(files.model).arg(QFileInfo(files.model).size())
                      .arg(error.isEmpty() ? QStringLiteral("rejected without an exception") : error));
        return error.isEmpty() ? LoadResult::Rejected : LoadResult::Damaged;
    }
    m_loadedDir = modelDir;
    return LoadResult::Ready;
}

void SherpaTtsEngine::run(const Request& request, quint64 generation)
{
    if (generation != m_generation.load()) return;

    const LoadResult loaded = load(request.modelDir);
    if (generation != m_generation.load()) return;
    if (loaded == LoadResult::Damaged) {
        emit voiceDamaged(request.tag, request.modelDir);
        return;
    }
    if (loaded == LoadResult::Rejected) {
        emit failed(request.tag, QStringLiteral("音色加载失败，原因见日志"));
        return;
    }

    const int speakers = SherpaOnnxOfflineTtsNumSpeakers(m_tts);
    const int speaker = request.speaker < speakers ? request.speaker : 0;

    QElapsedTimer timer;
    timer.start();
    SherpaOnnxGenerationConfig generation_config{};
    generation_config.sid = speaker;
    generation_config.speed = request.speed;
    generation_config.silence_scale = 0.2f;
    const int sampleRate = SherpaOnnxOfflineTtsSampleRate(m_tts);
    int chunks = 0;
    qint64 firstChunkMs = 0;
    // 按句交出去播放，不等整段合成完；返回 false 让 sherpa 提前停下
    ChunkHandler handler = [&](const float* samples, int32_t n) {
        if (generation != m_generation.load()) return false;
        if (samples && n > 0) {
            if (chunks++ == 0) firstChunkMs = timer.elapsed();
            emit synthesized(request.tag, std::vector<float>(samples, samples + n), sampleRate, speakers);
        }
        return true;
    };
    const QByteArray text = request.text.toUtf8();
    QString error;
    const SherpaOnnxGeneratedAudio* audio = ModelLoadCheck::callGuarded(
        error, &SherpaOnnxOfflineTtsGenerateWithConfig, m_tts, text.constData(), &generation_config, onChunk, &handler);

    // 有的模型不回调，只在最后给整段
    if (chunks == 0 && audio && audio->samples && audio->n > 0) handler(audio->samples, audio->n);
    if (audio) SherpaOnnxDestroyOfflineTtsGeneratedAudio(audio);

    if (!error.isEmpty()) {
        // 能加载、一合成就抛异常，也是文件坏了。必须卸掉：不然重新下载之后用的还是内存里这个
        LOG_ERROR(QString("TTS synthesis threw, voice %1: %2").arg(request.modelDir, error));
        unload();
    }
    if (generation != m_generation.load()) return;
    if (!error.isEmpty()) {
        emit voiceDamaged(request.tag, request.modelDir);
        return;
    }
    if (chunks == 0) {
        LOG_WARN("TTS produced no audio");
        emit failed(request.tag, QStringLiteral("合成结果为空，请检查文字语言与音色是否一致"));
        return;
    }
    LOG_INFO(QString("TTS synthesized %1 chars in %2 ms, first audio after %3 ms")
                 .arg(request.text.size()).arg(timer.elapsed()).arg(firstChunkMs));
    emit synthesized(request.tag, {}, sampleRate, speakers);
    emit voiceWorks(request.modelDir);
}

#else   // 不含语音合成：不碰 sherpa 的接口，macOS 的主程序根本不链接它

bool SherpaTtsEngine::isSupported() { return false; }
SherpaTtsEngine::SherpaTtsEngine(QObject* parent) : QObject(parent) {}
SherpaTtsEngine::~SherpaTtsEngine() = default;
void SherpaTtsEngine::cancel() {}
void SherpaTtsEngine::releaseModel() {}

void SherpaTtsEngine::synthesize(const Request& request)
{
    emit failed(request.tag, QStringLiteral("这个平台的软件版本不含语音合成，无法朗读"));
}

#endif
