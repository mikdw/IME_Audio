#pragma once
#include <QObject>
#include <QString>
#include <QStringList>


class TextPostProcessor : public QObject {
    Q_OBJECT
public:
    explicit TextPostProcessor(QObject *parent = nullptr);

    void setReplaceRules(const QString& rules);
    void setLanguage(const QString& lang);
    void setAutoPunctuation(bool on) { m_autoPunctuation = on; }
    void setKeepFillers(bool on) { m_keepFillers = on; }

    QString postProcess(const QString& rawText);
    QString addAutoPunctuation(const QString& text, const QString& language);

    bool endsWithSentencePunctuation(const QString& text) const;
    static QString removeChineseFillers(const QString& text);
    static QString stripLeadingPunctuation(const QString& text);
    QString pickSuffix(const QString& text, const QString& language) const;
    static bool isShortUtterance(const QString& text, const QString& language);
    static constexpr int kShortCjkChars = 4;

private:
    QString m_replaceRules;
    QString m_language;
    bool m_autoPunctuation = true;
    bool m_keepFillers = false;
};
