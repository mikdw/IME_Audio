#pragma once
#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVector>
#include <functional>

// @brief 实时字幕的内容模型
// 一句话：Active → Pending（已切出转录，仍显示中间文本）→ Final（正式结果替换）。同一时间只显示当前一句，最后一句停留 kFinalLingerMs。
class LiveCaptionModel : public QObject
{
    Q_OBJECT
public:
    enum class State { Active, Pending, Final };

    struct Sentence {
        QString text;
        State state = State::Active;
        qint64 stamp = 0;
        quint64 epoch = 0;
        quint64 id = 0;
    };

    struct Segment {
        QString text;
        bool isFinal = false;
    };

    static constexpr qint64 kFinalLingerMs = 4000;
    static constexpr qint64 kPendingTimeoutMs = 60000;

    explicit LiveCaptionModel(QObject *parent = nullptr);

    // 浅色字和正式结果的专有名词一致
    void setTextFilter(std::function<QString(const QString &)> filter) { m_filter = std::move(filter); }
    void setSpeaking(bool speaking);
    void setPartial(quint64 epoch, const QString &text);
    void onUtteranceReady(quint64 id, qint64 nowMs = -1);
    void onTranscribed(quint64 id, const QString &finalText, qint64 nowMs = -1);

    bool expire(qint64 nowMs = -1);
    void clear();

    // 某一句的流式文字（不经文字过滤器），保留到它出正式结果为止，即使显示上已经换到下一句。
    // 识别器对这一句返回空时用它顶上。取走后即删除
    QString takeStreamText(quint64 id);
    // 这一句是两段音频合并重识别的，流式文字只有后半段，不能顶替
    void discardStreamText(quint64 id) { m_streamTexts.remove(id); }

    // 实时转录页的“正在说的话”：还没有成为列表里一行的文字，按说话顺序——先是已切出、等结果的句子，
    // 再是正在说的这句。和上面悬浮字幕的内容分开记：字幕只留当前一句，这里识别得再慢也一句不丢
    QString liveText() const;
    // 这一句已经在列表里有行了（或不会有行了）
    void markRow(quint64 id);
    // 会话结束：剩下的都不会再变成行
    void dropLiveText();

    QVector<Segment> segments() const;
    QString plainText() const;
    // 刚切出、正送去转录的那一句的流式文字；没有（字幕没开、流式模型没出字）返回空。供按读音挑热词用
    QString pendingText() const;
    bool isEmpty() const;
    quint64 epoch() const { return m_epoch; }

    static QString separatorBetween(const QString &prev, const QString &next);
    static QString normalizePartial(const QString &raw);

signals:
    void changed();
    void epochChanged(quint64 epoch);
    void liveTextChanged();

private:
    static qint64 resolveNow(qint64 nowMs);
    void touch();
    void applyPartial(quint64 epoch, const QString &text);
    void updateUnrowed(quint64 epoch, const QString &text);

    // id 0：正在说，还没切出；final：已是正式结果，不再跟着流式文字变
    struct Unrowed { quint64 id = 0; quint64 epoch = 0; QString text; bool final = false; };
    QVector<Unrowed> m_unrowed;
    QVector<Sentence> m_sentences;
    quint64 m_epoch = 0;
    bool m_speaking = false;
    struct Held { quint64 epoch = 0; QString text; };
    Held m_held;
    QHash<quint64, Held> m_streamTexts;   // id → 这一句的流式文字
    QHash<quint64, QString> m_rawPartials; // epoch → 还没切句时的流式文字
    std::function<QString(const QString &)> m_filter;
    QTimer *m_expireTimer = nullptr;
};
