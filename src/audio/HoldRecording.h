#pragma once
#include <QByteArray>

// @brief 自动监听开着时按住说话，整段录音的去留。纯逻辑。
// 一次按住通常只有一两秒，断句器往往来不及断出句子：松开时一句都没交出过，就把整段送识别；
// 交出过一句之后仍按断句器的来，整段不再留。
class HoldRecording {
public:
    enum class Release { Nothing, Whole, Pieces };

    // limit：整段最多留这么多字节，与单句上限一致
    void begin(qsizetype limit)
    {
        reset();
        m_active = true;
        m_limit = limit;
    }
    void reset()
    {
        m_active = m_trimmed = false;
        m_audio.clear();
    }
    void append(const QByteArray& chunk)
    {
        if (!m_active) return;
        m_audio.append(chunk);
        if (m_audio.size() <= m_limit) return;
        m_audio.remove(0, m_audio.size() - m_limit);
        m_trimmed = true;
    }

    bool active() const { return m_active; }
    const QByteArray& audio() const { return m_audio; }

    // 松开时送什么。hasPieces：断句器手里还有没交的语音；hearsSpeech(整段)：里面有没有人声
    template <typename HearsSpeech>
    Release release(bool hasPieces, HearsSpeech&& hearsSpeech) const
    {
        if (!m_active) return Release::Pieces;
        // 断句器手里的可能只是其中一截，整段更全；超过上限丢了开头时反过来
        if (hasPieces) return m_trimmed ? Release::Pieces : Release::Whole;
        // 没说话就松开：什么都不送，否则识别器会对着噪声编出字来
        return !m_audio.isEmpty() && hearsSpeech(m_audio) ? Release::Whole : Release::Nothing;
    }

private:
    bool m_active = false;
    bool m_trimmed = false;
    qsizetype m_limit = 0;
    QByteArray m_audio;
};
