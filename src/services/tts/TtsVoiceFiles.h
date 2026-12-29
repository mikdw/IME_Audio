#pragma once
#include <QString>
#include <QStringList>

// @brief 音色目录里合成要用的文件，以及它们有没有坏。不依赖 sherpa，便于单测
struct TtsVoiceFiles {
    // voiceId 为空时取目录名；目录是解压用的临时目录、或经符号链接解析过时，目录名说明不了是哪个音色
    explicit TtsVoiceFiles(const QString& voiceDir, const QString& voiceId = {});

    // 第一个缺少或坏掉的文件，没有则为空。必须在交给 sherpa 之前查：这些坏法它不抛异常，而是直接结束整个程序
    // （音素表、MeloTTS 的词典读不下去，发音数据是空的）、死循环（发音数据只有一半），或照样加载、读不出声音。
    // 模型和 .fst 只有一半这里看不出来，加载时会抛异常
    QString damaged() const;

    QString dir;
    QString id;
    // 目录里没有的为空
    QString model;
    QString tokens;
    QString espeakDir;
    QString lexicon;
    QStringList ruleFsts;

private:
    bool tokensReadable() const;
    bool lexiconReadable() const;
    QString damagedInEspeak() const;
};
