#include "EngineProtocol.h"

#include <QDataStream>
#include <QIODevice>
#include <QtEndian>

#include "config/AppConfig.h"

namespace EngineProtocol {

namespace {
// 发和收共用一份字段顺序，免得两边改漏
template <typename Stream, typename M>
void fields(Stream& s, M& m)
{
    const auto pass = [&s](auto&... field) {
        if constexpr (std::is_const_v<M>) (s << ... << field);
        else (s >> ... >> field);
    };
    pass(m.id, m.backend, m.vadPath, m.languageModel, m.localModelRepoId, m.hotwords, m.autoLanguage,
         m.useGpu, m.threads, m.hotscores, m.voiceThreshold, m.isReload, m.usePunctuation, m.sampleRate);
    pass(m.ok, m.changed, m.streamHotwords, m.repoIds, m.repoId, m.cudaFailed,
         m.text, m.error, m.language, m.level);
    pass(m.position, m.begin, m.epoch, m.segment, m.silenceMs, m.minRecordMs, m.maxSegmentMs, m.score);
    pass(m.path, m.modelPath, m.vocalsPath, m.separate, m.stage, m.done, m.total);
}
}

void setConfig(Message& m, const AppConfig& c)
{
    m.backend = static_cast<int>(c.backend);
    m.vadPath = c.sherpa.vadPath;
    m.languageModel = c.sherpa.languageModel;
    m.localModelRepoId = c.sherpa.localModelRepoId;
    m.hotwords = c.sherpa.hotwords;
    m.hotscores = c.sherpa.hotscores;
    m.autoLanguage = c.sherpa.autoLanguage;
    m.useGpu = c.sherpa.useGpu;
    m.threads = c.sherpa.threads;
    m.voiceThreshold = c.audio.voiceThreshold;
}

AppConfig configOf(const Message& m)
{
    AppConfig c;
    c.backend = static_cast<AsrBackendKind>(m.backend);
    c.sherpa.vadPath = m.vadPath;
    c.sherpa.languageModel = m.languageModel;
    c.sherpa.localModelRepoId = m.localModelRepoId;
    c.sherpa.hotwords = m.hotwords;
    c.sherpa.hotscores = m.hotscores;
    c.sherpa.autoLanguage = m.autoLanguage;
    c.sherpa.useGpu = m.useGpu;
    c.sherpa.threads = m.threads;
    c.audio.voiceThreshold = m.voiceThreshold;
    return c;
}

QByteArray encodeHead(const Message& m)
{
    QByteArray out(kHeaderBytes, '\0');
    {
        QDataStream s(&out, QIODevice::WriteOnly | QIODevice::Append);
        s << quint8(m.type) << quint8(kVersion);
        fields(s, m);
        s << m.utteranceHotwords.has_value() << m.utteranceHotwords.value_or(QString());
        s << m.provider.repoId << qint32(m.provider.provider) << m.provider.requestedCuda << m.provider.success;
    }
    qToLittleEndian(quint32(out.size() - kHeaderBytes), out.data());
    qToLittleEndian(quint32(m.audio.size()), out.data() + 4);
    return out;
}

bool parseLengths(const char* header, quint32* body, quint32* audio)
{
    *body = qFromLittleEndian<quint32>(header);
    *audio = qFromLittleEndian<quint32>(header + 4);
    return *body > 0 && *body <= kMaxBody && *audio <= kMaxAudio;
}

bool decodeBody(const QByteArray& body, Message* m)
{
    QDataStream s(body);
    quint8 type = 0, version = 0;
    s >> type >> version;
    m->type = static_cast<Type>(type);
    m->version = version;
    // 另一个版本的字段对不上，后面的不读，由收的一方按版本处理
    if (version != kVersion) return s.status() == QDataStream::Ok;
    fields(s, *m);
    bool hasHotwords = false;
    QString hotwords;
    s >> hasHotwords >> hotwords;
    if (hasHotwords) m->utteranceHotwords = hotwords;
    qint32 provider = 0;
    s >> m->provider.repoId >> provider >> m->provider.requestedCuda >> m->provider.success;
    m->provider.provider = static_cast<GpuProvider>(provider);
    return s.status() == QDataStream::Ok && s.atEnd();
}

std::optional<Message> Reader::next()
{
    if (m_broken || m_buffer.size() < kHeaderBytes) return std::nullopt;
    quint32 body = 0, audio = 0;
    if (!parseLengths(m_buffer.constData(), &body, &audio)) {
        m_broken = true;
        return std::nullopt;
    }
    const qsizetype total = qsizetype(kHeaderBytes) + body + audio;
    if (m_buffer.size() < total) return std::nullopt;
    Message m;
    if (!decodeBody(m_buffer.mid(kHeaderBytes, body), &m)) {
        m_broken = true;
        return std::nullopt;
    }
    m.audio = m_buffer.mid(kHeaderBytes + body, audio);
    m_buffer.remove(0, total);
    return m;
}

}
