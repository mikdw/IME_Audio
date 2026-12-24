#include "CaptionTokenTrack.h"

#include <algorithm>
#include <limits>

namespace {

bool isIdeograph(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x3040 && u <= 0x30FF) || (u >= 0x3400 && u <= 0x9FFF) || (u >= 0xF900 && u <= 0xFAFF);
}

bool hasLetterOrNumber(const QString& s)
{
    return std::any_of(s.begin(), s.end(), [](QChar c) { return c.isLetterOrNumber(); });
}

// 与 sherpa-onnx 拼 Paraformer 结果文字的规则一致
QString joinWordPieces(const QStringList& tokens)
{
    QString text;
    bool merging = false;
    for (qsizetype i = 0; i < tokens.size(); ++i) {
        const QString& token = tokens[i];
        if (token.isEmpty()) continue;
        if (token.size() > 2 && token.endsWith(QLatin1String("@@"))) {
            if (!merging) text += QLatin1Char(' ');
            text += token.chopped(2);
            merging = true;
        } else if (token[0].unicode() < 0x80) {
            if (!merging) text += QLatin1Char(' ');
            text += token;
            merging = false;
        } else {
            if (i > 0 && !tokens[i - 1].isEmpty() && tokens[i - 1][0].unicode() < 0x80) text += QLatin1Char(' ');
            text += token;
            merging = false;
        }
    }
    return text.trimmed();
}

}

void CaptionTokenTrack::reset(quint64 epoch)
{
    m_tokens.clear();
    m_streamFirst = 0;
    m_epochs = { Epoch{ epoch, 0, {} } };
}

QList<StreamWord> CaptionTokenTrack::update(const std::vector<std::string>& tokens, const std::vector<float>& timestamps,
                                            qint64 streamBase, qint64 previousDecode, qint64 decode, int sampleRate)
{
    const bool timed = timestamps.size() == tokens.size();
    m_wordPieces = !timed;
    const qsizetype known = m_tokens.size() - m_streamFirst;
    const qsizetype count = static_cast<qsizetype>(tokens.size());
    if (count < known) m_tokens.resize(std::max<qsizetype>(0, m_streamFirst + count));

    QList<StreamWord> words;
    for (qsizetype i = 0; i < count; ++i) {
        QString text = QString::fromStdString(tokens[static_cast<size_t>(i)]);
        text.replace(QChar(0x2581), QLatin1Char(' '));
        // 贪心解码只追加；改了字（束搜索）时位置沿用
        if (i < known) {
            if (m_streamFirst + i >= 0) m_tokens[m_streamFirst + i].text = text;
            continue;
        }
        const qint64 pos = timed
            ? streamBase + static_cast<qint64>(timestamps[static_cast<size_t>(i)] * sampleRate)
            : previousDecode + (decode - previousDecode) * (i - known + 1) / (count - known);

        if (hasLetterOrNumber(text)) {
            const QString previous = m_tokens.isEmpty() ? QString() : m_tokens.last().text;
            const bool start = i == 0 || isIdeograph(text.back())
                || text.startsWith(QLatin1Char(' ')) || previous.trimmed().isEmpty()
                || (m_wordPieces && !previous.endsWith(QLatin1String("@@")));
            words.append({ pos, start });
        }
        m_tokens.append({ text, pos, i == 0 });
    }
    return words;
}

void CaptionTokenTrack::cut(quint64 epoch, qint64 position)
{
    m_epochs.append({ epoch, std::max(position, m_epochs.last().from), {} });
    if (m_epochs.size() <= kKeptEpochs) return;
    m_epochs.removeFirst();
    const qint64 oldest = m_epochs.first().from;
    qsizetype drop = 0;
    while (drop < m_tokens.size() && m_tokens[drop].pos < oldest) ++drop;
    m_tokens.remove(0, drop);
    m_streamFirst -= drop;   // 可能变负：当前流开头的 token 已丢，下标仍对得上
}

quint64 CaptionTokenTrack::epochAt(qint64 pos) const
{
    for (qsizetype i = m_epochs.size() - 1; i > 0; --i) {
        if (pos >= m_epochs[i].from) return m_epochs[i].epoch;
    }
    return m_epochs.first().epoch;
}

QString CaptionTokenTrack::textOf(quint64 epoch) const
{
    QStringList parts;
    quint64 owner = m_epochs.first().epoch;
    for (qsizetype i = 0; i < m_tokens.size(); ++i) {
        const Token& token = m_tokens[i];
        // 标点跟着它前面的字走：模型给句号的时间戳常落在切点之后，否则下一句会以句号开头
        if (i == 0 || hasLetterOrNumber(token.text)) owner = epochAt(token.pos);
        if (owner != epoch) continue;
        const bool glued = !m_wordPieces && token.streamStart && !parts.isEmpty() && !token.text.isEmpty()
            && !isIdeograph(token.text.front()) && token.text.front().isLetterOrNumber();
        parts.append(glued ? QLatin1Char(' ') + token.text : token.text);
    }
    return m_wordPieces ? joinWordPieces(parts) : parts.join(QString()).trimmed();
}

QList<std::pair<quint64, QString>> CaptionTokenTrack::takeChanges()
{
    QList<std::pair<quint64, QString>> changes;
    for (Epoch& e : m_epochs) {
        const QString text = textOf(e.epoch);
        if (text == e.reported) continue;
        e.reported = text;
        changes.append({ e.epoch, text });
    }
    return changes;
}
