#include "TranscriptLineModel.h"
#include <QRegularExpression>
#include <QStringList>

namespace {
const QString kTimeFormat = QStringLiteral("hh:mm:ss");
}

TranscriptLineModel::TranscriptLineModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

namespace {
const QString kTranslationMark = QStringLiteral(">> ");
}

int TranscriptLineModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_entries.size();
}

QVariant TranscriptLineModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= m_entries.size()) return {};
    const Entry& e = m_entries.at(index.row());
    if (role == Qt::DisplayRole) return e.text;
    if (role == TimeRole) return e.time.isValid() ? e.time.toString(kTimeFormat) : QString();
    if (role == TranslationRole) return e.translation;
    if (role == VoiceRole) return static_cast<int>(e.voice);
    if (role == LanguageRole) return e.language;
    return {};
}

QString TranscriptLineModel::singleLine(const QString& text)
{
    // U+2028 这些行分隔符排版时同样会换行
    static const QRegularExpression kLineBreaks(
        QStringLiteral("\\s*[\\r\\n\\x{000B}\\x{000C}\\x{0085}\\x{2028}\\x{2029}]+\\s*"));
    QString t = text.trimmed();
    t.replace(kLineBreaks, QStringLiteral(" "));
    // 制表符画出来和量出来的宽度对不上
    t.replace(QLatin1Char('\t'), QLatin1Char(' '));
    return t;
}

void TranscriptLineModel::setVoiceState(quint64 key, VoiceState state)
{
    for (int row = m_entries.size() - 1; row >= 0; --row) {
        Entry& e = m_entries[row];
        if (!e.hasKey || e.key != key) continue;
        e.voice = state;
        emit voiceStateChanged();
        return;
    }
}

void TranscriptLineModel::add(const QString& text, const QTime& time, const QString& translation,
                              std::optional<quint64> key, const QString& language)
{
    const QString t = singleLine(text);
    if (t.isEmpty()) return;
    const int row = m_entries.size();
    beginInsertRows({}, row, row);
    Entry e;
    e.time = time;
    e.text = t;
    e.translation = singleLine(translation);
    e.language = language;
    e.key = key.value_or(0);
    e.hasKey = key.has_value();
    m_entries.append(e);
    endInsertRows();
}

void TranscriptLineModel::addPending(quint64 key, const QString& text, const QTime& time, const QString& language)
{
    const QString t = singleLine(text);
    if (t.isEmpty()) return;
    int row = m_entries.size();
    // 最高位区分听写和听对方两条通道：两边的序号各自从 0 数，只在同一通道内排序
    while (row > 0 && m_entries.at(row - 1).waiting && m_entries.at(row - 1).key > key
           && (m_entries.at(row - 1).key >> 63) == (key >> 63)) --row;
    beginInsertRows({}, row, row);
    Entry e;
    e.time = time;
    e.text = t;
    e.language = language;
    e.key = key;
    e.hasKey = true;
    e.waiting = true;
    e.pendingText = t;
    m_entries.insert(row, e);
    endInsertRows();
}

bool TranscriptLineModel::completePending(quint64 key, const QString& text, const QString& translation)
{
    for (int row = m_entries.size() - 1; row >= 0; --row) {
        Entry& e = m_entries[row];
        if (!e.waiting || e.key != key) continue;
        if (e.text == e.pendingText && !singleLine(text).isEmpty()) e.text = singleLine(text);
        e.translation = singleLine(translation);
        e.waiting = false;
        e.pendingText.clear();
        emit dataChanged(index(row), index(row));
        return true;
    }
    return false;
}

bool TranscriptLineModel::hasTranslation() const
{
    for (const Entry& e : m_entries) {
        if (!e.translation.isEmpty()) return true;
    }
    return false;
}

QString TranscriptLineModel::translationLinesText(const QList<int>& rows, bool withTime) const
{
    QStringList lines;
    for (int row : rows) {
        if (row < 0 || row >= m_entries.size()) continue;
        Entry e = m_entries.at(row);
        if (e.translation.isEmpty()) continue;
        e.text = e.translation;
        e.language.clear();   // 标签说的是原文的语言，贴在译文上是错的
        lines << lineOf(e, withTime);
    }
    return lines.join(QLatin1Char('\n'));
}

QString TranscriptLineModel::allTranslationText(bool withTime) const
{
    QList<int> rows;
    rows.reserve(m_entries.size());
    for (int i = 0; i < m_entries.size(); ++i) rows << i;
    return translationLinesText(rows, withTime);
}

void TranscriptLineModel::clear()
{
    if (m_entries.isEmpty()) return;
    beginResetModel();
    m_entries.clear();
    endResetModel();
}

bool TranscriptLineModel::setText(int row, const QString& text)
{
    if (row < 0 || row >= m_entries.size()) return false;
    const QString t = singleLine(text);
    if (t.isEmpty() || t == m_entries.at(row).text) return false;
    m_entries[row].text = t;
    emit dataChanged(index(row), index(row));
    return true;
}

bool TranscriptLineModel::setTranslation(int row, const QString& translation)
{
    if (row < 0 || row >= m_entries.size()) return false;
    const QString t = singleLine(translation);
    if (t == m_entries.at(row).translation) return false;
    m_entries[row].translation = t;
    emit dataChanged(index(row), index(row));
    return true;
}

QString TranscriptLineModel::translationAt(int row) const
{
    return row >= 0 && row < m_entries.size() ? m_entries.at(row).translation : QString();
}

QString TranscriptLineModel::textAt(int row) const
{
    return row >= 0 && row < m_entries.size() ? m_entries.at(row).text : QString();
}

QString TranscriptLineModel::lineOf(const Entry& e, bool withTime)
{
    if (!withTime || !e.time.isValid()) return e.text;
    const QString mark = e.language.isEmpty() ? e.time.toString(kTimeFormat)
                                              : e.time.toString(kTimeFormat) + QLatin1Char(' ') + e.language;
    return QStringLiteral("[%1] %2").arg(mark, e.text);
}

QString TranscriptLineModel::linesText(const QList<int>& rows, bool withTime) const
{
    QStringList lines;
    lines.reserve(rows.size());
    for (int row : rows) {
        if (row >= 0 && row < m_entries.size()) lines << lineOf(m_entries.at(row), withTime);
    }
    return lines.join(QLatin1Char('\n'));
}

QString TranscriptLineModel::allText(bool withTime) const
{
    QStringList lines;
    lines.reserve(m_entries.size());
    for (const Entry& e : m_entries) lines << lineOf(e, withTime);
    return lines.join(QLatin1Char('\n'));
}

QString TranscriptLineModel::serialize() const
{
    QStringList lines;
    lines.reserve(m_entries.size());
    for (const Entry& e : m_entries) {
        lines << lineOf(e, true);
        if (!e.translation.isEmpty()) lines << kTranslationMark + e.translation;
    }
    return lines.join(QLatin1Char('\n'));
}

void TranscriptLineModel::restore(const QString& serialized)
{
    static const QRegularExpression kPrefixed(QStringLiteral("^\\[(\\d{2}:\\d{2}:\\d{2})(?: (zh|en|tl|hi))?\\] (.*)$"));
    QList<Entry> entries;
    const QStringList lines = serialized.split(QLatin1Char('\n'));
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty()) continue;
        if (line.startsWith(kTranslationMark) && !entries.isEmpty() && entries.last().time.isValid()
            && entries.last().translation.isEmpty()) {
            entries.last().translation = singleLine(line.mid(kTranslationMark.size()));
            continue;
        }
        const QRegularExpressionMatch m = kPrefixed.match(line);
        const QTime time = m.hasMatch() ? QTime::fromString(m.captured(1), kTimeFormat) : QTime();
        const QString text = time.isValid() ? m.captured(3).trimmed() : line;
        if (!text.isEmpty()) entries.append({ time, singleLine(text), {}, time.isValid() ? m.captured(2) : QString() });
    }
    beginResetModel();
    m_entries = std::move(entries);
    endResetModel();
}
