#pragma once
#include <QAbstractListModel>
#include <QList>
#include <QString>
#include <QTime>
#include <optional>

// 这一句译文的朗读进度，只在本次运行内显示，不存盘
enum class VoiceState { None, Synthesizing, Playing, Done, Failed };

// @brief 实时转录稿子：每句一行，按时间从早到晚追加，不设上限。
class TranscriptLineModel : public QAbstractListModel
{
    Q_OBJECT
public:
    enum Roles { TimeRole = Qt::UserRole + 1, TranslationRole, VoiceRole, LanguageRole };

    explicit TranscriptLineModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;

    // translation 是同一句的译文（没开翻译时为空，右栏对应空行），随稿子一起存盘
    // language 是原文的语言代码（zh / en / tl / hi），只有自动识别语言模式下的句子有
    void add(const QString& text, const QTime& time = QTime::currentTime(), const QString& translation = {},
             std::optional<quint64> key = {}, const QString& language = {});
    void setVoiceState(quint64 key, VoiceState state);
    void clear();
    QString textAt(int row) const;

    // 要翻译的句子先把原文放进来（key 是识别服务里的序号，按序号排位，保证顺序不乱），
    // 译文好了用 completePending 补上；找不到这一行（如期间被清空）返回 false
    void addPending(quint64 key, const QString& text, const QTime& time = QTime::currentTime(),
                    const QString& language = {});
    bool completePending(quint64 key, const QString& text, const QString& translation);

    QString linesText(const QList<int>& rows, bool withTime) const;
    QString allText(bool withTime) const;
    bool hasTranslation() const;
    QString translationLinesText(const QList<int>& rows, bool withTime) const;
    QString allTranslationText(bool withTime) const;
    QString translationAt(int row) const;
    // 用户手动修正某一句：原文不允许改成空（会让这一行消失），译文可以清空；返回是否真的改动了
    bool setText(int row, const QString& text);
    bool setTranslation(int row, const QString& translation);

    // 存盘格式：每句 "[hh:mm:ss] 原文"（带语言的是 "[hh:mm:ss tl] 原文"），有译文的下一行接 ">> 译文"；
    // 无译文时与 allText(true) 相同，老稿子照常读回
    QString serialize() const;
    void restore(const QString& serialized);

signals:
    // 不走 dataChanged：QListView 收到它会整表重排，长稿子下一次上百毫秒
    void voiceStateChanged();

private:
    struct Entry {
        QTime time;
        QString text;
        QString translation;
        QString language;         // 原文的语言代码，普通模式为空
        // 等译文的句子的识别序号。序号从 0 开始，"是否在等待"必须单独记，不能拿 key == 0 当哨兵
        quint64 key = 0;
        bool hasKey = false;      // 从存盘恢复的行没有序号
        VoiceState voice = VoiceState::None;
        bool waiting = false;     // 不存盘
        QString pendingText;      // 先显示的原文；补译文时用户已手动改过原文就不再覆盖
    };
    static QString lineOf(const Entry& e, bool withTime);
    static QString singleLine(const QString& text);

    QList<Entry> m_entries;
};
