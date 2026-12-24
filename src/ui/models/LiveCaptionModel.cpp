#include "LiveCaptionModel.h"
#include <QDateTime>
#include <QRegularExpression>
#include <utility>

bool isCjk(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x2E80 && u <= 0x9FFF) || (u >= 0xAC00 && u <= 0xD7AF)
        || (u >= 0xF900 && u <= 0xFAFF) || (u >= 0xFF00 && u <= 0xFFEF);
}
QString LiveCaptionModel::normalizePartial(const QString &raw)
{
    QString s = raw.simplified();
    if (s.isEmpty()) return s;

    // 英文流式模型输出全大写；仅处理纯英文文本，夹着中日韩文字时大写词多半是缩写，保持原样
    bool hasUpper = false, hasLower = false, hasCjk = false;
    for (QChar c : s) {
        if (c.isUpper()) hasUpper = true;
        else if (c.isLower()) hasLower = true;
        else if (isCjk(c)) hasCjk = true;
    }
    if (hasUpper && !hasLower && !hasCjk) {
        s = s.toLower();
        static const QRegularExpression kLoneI(QStringLiteral("\\bi\\b"));
        s.replace(kLoneI, QStringLiteral("I"));
        for (int i = 0; i < s.size(); ++i) {
            if (s[i].isLetter()) { s[i] = s[i].toUpper(); break; }
        }
    }
    return s;
}

LiveCaptionModel::LiveCaptionModel(QObject *parent)
    : QObject(parent)
{
    m_expireTimer = new QTimer(this);
    m_expireTimer->setInterval(500);
    connect(m_expireTimer, &QTimer::timeout, this, [this]() { expire(); });
}

qint64 LiveCaptionModel::resolveNow(qint64 nowMs)
{
    return nowMs >= 0 ? nowMs : QDateTime::currentMSecsSinceEpoch();
}

void LiveCaptionModel::touch()
{
    if (m_sentences.isEmpty()) m_expireTimer->stop();
    else if (!m_expireTimer->isActive()) m_expireTimer->start();
    emit changed();
}

void LiveCaptionModel::setSpeaking(bool speaking)
{
    m_speaking = speaking;
    if (speaking && !m_held.text.isEmpty()) {
        const Held held = std::exchange(m_held, {});
        applyPartial(held.epoch, held.text);
    }
}

void LiveCaptionModel::setPartial(quint64 epoch, const QString &text)
{
    applyPartial(epoch, text);
}

void LiveCaptionModel::applyPartial(quint64 epoch, const QString &text)
{
    QString t = normalizePartial(text);
    // 空串也要记：切句时字会挪到下一句
    bool cutAlready = false;
    for (Held &held : m_streamTexts) {
        if (held.epoch != epoch) continue;
        held.text = t;
        cutAlready = true;
    }
    if (!cutAlready && epoch == m_epoch) m_rawPartials[epoch] = t;
    if (m_filter && !t.isEmpty()) t = m_filter(t);
    updateUnrowed(epoch, t);

    // 流式解码落后于切句：句尾几个字常在切句之后才解出来，按 epoch 找回那一句继续更新
    for (int i = m_sentences.size() - 1; i >= 0; --i) {
        Sentence &s = m_sentences[i];
        if (s.epoch != epoch) continue;
        // 已被正式结果替换；流式识别偶尔会整个撤回成空串，保留上一次的文字以免闪烁
        if (s.state == State::Final || t.isEmpty() || s.text == t) return;
        s.text = t;
        touch();
        return;
    }
    if (epoch != m_epoch) return;
    if (t.isEmpty()) {
        m_held = {};   // 字已经归了上一句，开口后不能再从这里补出来
        return;
    }
    // VAD 判定开口比流式出字晚，且引擎只在文字变化时发结果：这段时间的结果先留着，确认在说话后补上，静音噪声不会进字幕
    if (!m_speaking) {
        m_held = { epoch, text };
        return;
    }
    m_sentences.clear();
    m_sentences.append({t, State::Active, resolveNow(-1), epoch});
    touch();
}

void LiveCaptionModel::onUtteranceReady(quint64 id, qint64 nowMs)
{
    const qint64 now = resolveNow(nowMs);
    if (!m_sentences.isEmpty() && m_sentences.last().state == State::Active) {
        m_sentences.last().state = State::Pending;
        m_sentences.last().stamp = now;
        m_sentences.last().id = id;
    } else {
        m_sentences.append({QString(), State::Pending, now, m_epoch, id});
    }
    const QString raw = m_rawPartials.take(m_epoch);
    if (!m_unrowed.isEmpty() && m_unrowed.last().id == 0 && m_unrowed.last().epoch == m_epoch) {
        m_unrowed.last().id = id;
    } else {
        m_unrowed.append({ id, m_epoch, m_filter && !raw.isEmpty() ? m_filter(raw) : raw });
    }
    m_streamTexts.insert(id, { m_epoch, raw });
    ++m_epoch;
    m_held = {};
    emit epochChanged(m_epoch);
    touch();
    emit liveTextChanged();
}

void LiveCaptionModel::onTranscribed(quint64 id, const QString &finalText, qint64 nowMs)
{
    const qint64 now = resolveNow(nowMs);
    const QString t = finalText.trimmed();
    m_streamTexts.remove(id);
    // 没翻译又被扣下的句子要等一会儿才有行，期间显示正式结果
    for (Unrowed &u : m_unrowed) {
        if (u.id != id || t.isEmpty()) continue;
        u.final = true;
        if (u.text == t) continue;
        u.text = t;
        emit liveTextChanged();
    }

    for (int i = 0; i < m_sentences.size(); ++i) {
        if (m_sentences[i].state != State::Pending || m_sentences[i].id != id) continue;
        if (t.isEmpty()) {
            m_sentences.removeAt(i);
        } else {
            m_sentences[i].text = t;
            m_sentences[i].state = State::Final;
            m_sentences[i].stamp = now;
            // 没有流式模型时句子只在出正式结果时出现：新一句出结果，更早的句子随之清掉
            m_sentences.remove(0, i);
        }
        touch();
        return;
    }
}

bool LiveCaptionModel::expire(qint64 nowMs)
{
    const qint64 now = resolveNow(nowMs);
    const int before = m_sentences.size();
    for (int i = m_sentences.size() - 1; i >= 0; --i) {
        const Sentence &s = m_sentences[i];
        const bool stale = (s.state == State::Final && now - s.stamp >= kFinalLingerMs)
                        || (s.state == State::Pending && now - s.stamp >= kPendingTimeoutMs);
        if (stale) m_sentences.removeAt(i);
    }
    const bool changed = m_sentences.size() != before;
    if (changed) touch();
    else if (m_sentences.isEmpty()) m_expireTimer->stop();
    return changed;
}

void LiveCaptionModel::clear()
{
    const bool had = !m_sentences.isEmpty();
    m_sentences.clear();
    m_speaking = false;
    ++m_epoch;
    m_held = {};
    m_streamTexts.clear();
    m_rawPartials.clear();
    const bool hadLive = !m_unrowed.isEmpty();
    m_unrowed.clear();
    emit epochChanged(m_epoch);
    if (had) touch();
    else m_expireTimer->stop();
    if (hadLive) emit liveTextChanged();
}

void LiveCaptionModel::updateUnrowed(quint64 epoch, const QString &text)
{
    for (int i = m_unrowed.size() - 1; i >= 0; --i) {
        Unrowed &u = m_unrowed[i];
        if (u.epoch != epoch) continue;
        // 正在说的句子偶尔被整个撤回，保留上一次的文字以免闪烁；切出之后变空是字挪给了下一句
        if (u.final || u.text == text || (text.isEmpty() && u.id == 0)) return;
        u.text = text;
        emit liveTextChanged();
        return;
    }
    // 和字幕一样：没确认在说话时出的字先不显示（applyPartial 会留着，开口后补进来）
    if (text.isEmpty() || epoch != m_epoch || !m_speaking) return;
    m_unrowed.append({ 0, epoch, text });
    emit liveTextChanged();
}

QString LiveCaptionModel::liveText() const
{
    QString out;
    for (const Unrowed &u : m_unrowed) {
        if (u.text.isEmpty()) continue;
        out += separatorBetween(out, u.text) + u.text;
    }
    return out;
}

void LiveCaptionModel::markRow(quint64 id)
{
    for (int i = 0; i < m_unrowed.size(); ++i) {
        if (m_unrowed[i].id != id) continue;
        m_unrowed.removeAt(i);
        emit liveTextChanged();
        return;
    }
}

void LiveCaptionModel::dropLiveText()
{
    m_speaking = false;
    m_held = {};
    if (m_unrowed.isEmpty()) return;
    m_unrowed.clear();
    emit liveTextChanged();
}

QString LiveCaptionModel::takeStreamText(quint64 id)
{
    return m_streamTexts.take(id).text;
}

QString LiveCaptionModel::separatorBetween(const QString &prev, const QString &next)
{
    if (prev.isEmpty() || next.isEmpty()) return QString();
    if (isCjk(prev.back()) || isCjk(next.front())) return QString();
    return QStringLiteral(" ");
}

QVector<LiveCaptionModel::Segment> LiveCaptionModel::segments() const
{
    QVector<Segment> out;
    QString prevText;
    for (const Sentence &s : m_sentences) {
        if (s.text.isEmpty()) continue;
        const bool fin = s.state == State::Final;
        const QString sep = separatorBetween(prevText, s.text);
        if (!out.isEmpty() && out.last().isFinal == fin) {
            out.last().text += sep + s.text;
        } else {
            out.append({sep + s.text, fin});
        }
        prevText = s.text;
    }
    return out;
}

QString LiveCaptionModel::pendingText() const
{
    if (m_sentences.isEmpty() || m_sentences.last().state != State::Pending) return {};
    return m_sentences.last().text;
}

QString LiveCaptionModel::plainText() const
{
    QString all;
    for (const Segment &seg : segments()) all += seg.text;
    return all;
}

bool LiveCaptionModel::isEmpty() const
{
    for (const Sentence &s : m_sentences) {
        if (!s.text.isEmpty()) return false;
    }
    return true;
}
