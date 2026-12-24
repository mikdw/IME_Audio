#include "CaptionTokenTrack.h"

#include <algorithm>
#include <limits>

#include "services/hotword/PinyinTable.h"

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

// 两个识别器常写成同音的不同字
bool sameSound(QChar a, QChar b)
{
    if (a == b) return true;
    const PinyinTable& table = PinyinTable::builtin();
    const auto ids = [&table](QChar c) {
        QVector<int> out = table.alternateIds(c);
        out.append(table.syllableId(c));
        out.removeAll(-1);
        for (int& id : out) id = table.normId(id);
        return out;
    };
    const QVector<int> other = ids(b);
    const QVector<int> mine = ids(a);
    return std::any_of(mine.begin(), mine.end(), [&other](int id) { return other.contains(id); });
}

// 正式结果最后说出的那个汉字。数字规整会把「百分之十」写成 10%，按末位还原
QChar lastSpoken(const QString& text)
{
    const auto last = std::find_if(text.rbegin(), text.rend(), [](QChar c) { return c.isLetterOrNumber(); });
    if (last == text.rend()) return {};
    if (!last->isDigit()) return isIdeograph(*last) ? *last : QChar();
    const auto nonZero = std::find_if(last, text.rend(), [](QChar c) { return c != QLatin1Char('0'); });
    const auto zeros = std::min<qsizetype>(std::distance(last, nonZero), 4);
    return zeros > 0 ? QStringView(u"十百千万")[zeros - 1] : QStringView(u"零一二三四五六七八九")[last->digitValue()];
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
    if (!tokens.empty()) m_wordPieces = !timed;   // 空结果看不出是哪类模型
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
            : std::max(streamBase, previousDecode + (decode - previousDecode) * (i - known + 1) / (count - known) - kTokenDelay);

        if (hasLetterOrNumber(text)) {
            const QString previous = m_tokens.isEmpty() ? QString() : m_tokens.last().text;
            const bool start = i == 0 || isIdeograph(text.back())
                || text.startsWith(QLatin1Char(' ')) || previous.trimmed().isEmpty()
                || (m_wordPieces && !previous.endsWith(QLatin1String("@@")));
            words.append({ pos, start });
        }
        m_tokens.append({ text, pos, i == 0 });
    }
    claimLateTokens();
    return words;
}

void CaptionTokenTrack::cut(quint64 epoch, qint64 position, qint64 audioBegin)
{
    m_epochs.last().audioBegin = audioBegin;
    m_epochs.append({ epoch, std::max(position, m_epochs.last().from), {} });
    if (m_epochs.size() <= kKeptEpochs) return;
    m_epochs.removeFirst();
    const qint64 oldest = m_epochs.first().from;
    qsizetype drop = 0;
    while (drop < m_tokens.size() && m_tokens[drop].pos < oldest) ++drop;
    m_tokens.remove(0, drop);
    m_streamFirst -= drop;   // 可能变负：当前流开头的 token 已丢，下标仍对得上
}

void CaptionTokenTrack::setFinalText(quint64 epoch, const QString& text)
{
    for (Epoch& e : m_epochs) {
        if (e.epoch == epoch) e.finalTail = lastSpoken(text);
    }
    claimLateTokens();
}

void CaptionTokenTrack::claimLateTokens()
{
    if (!m_wordPieces) return;
    for (qsizetype i = 1; i < m_epochs.size(); ++i) {
        Epoch& e = m_epochs[i];
        const QChar expected = m_epochs[i - 1].finalTail;
        if (e.headChecked || expected.isNull()) continue;
        QChar tail;
        for (Token& token : m_tokens) {
            if (!hasLetterOrNumber(token.text)) continue;
            const qsizetype owner = indexAt(token.pos);
            if (owner == i - 1) tail = token.text.back();
            if (owner != i) continue;
            e.headChecked = true;
            if (token.text.size() == 1 && sameSound(token.text[0], expected)
                && (tail.isNull() || !sameSound(tail, expected))) {
                token.pos = e.from - 1;
            }
            break;
        }
    }
}

qsizetype CaptionTokenTrack::indexAt(qint64 pos) const
{
    for (qsizetype i = m_epochs.size() - 1; i > 0; --i) {
        if (pos >= m_epochs[i].from) return i;
    }
    return 0;
}

QString CaptionTokenTrack::textOf(quint64 epoch) const
{
    QStringList parts;
    bool mine = false;
    for (qsizetype i = 0; i < m_tokens.size(); ++i) {
        const Token& token = m_tokens[i];
        // 标点跟着它前面的字走：模型给句号的时间戳常落在切点之后，否则下一句会以句号开头
        if (i == 0 || hasLetterOrNumber(token.text)) {
            const Epoch& owner = m_epochs[indexAt(token.pos)];
            mine = owner.epoch == epoch && (owner.audioBegin < 0 || token.pos >= owner.audioBegin - kLeadTolerance);
        }
        if (!mine) continue;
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
