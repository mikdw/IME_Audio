#pragma once
#include <QString>
#include <QStringList>

// @brief 音色目录里合成要用的文件，以及它们有没有坏。不依赖 sherpa，便于单测
struct TtsVoiceFiles {
    explicit TtsVoiceFiles(const QString& voiceDir);

    // 第一个缺少或明显坏掉的文件，没有则为空。必须在交给 sherpa 之前查：这些坏法它不抛异常，
    // 而是直接结束整个程序（音素表格式不对、espeak-ng-data 是空的）或照样加载、读不出声音。
    // 模型和 .fst 只写了一半这里看不出来，加载时会抛异常
    QString damaged() const;

    QString dir;
    // 目录里没有的为空
    QString model;
    QString tokens;
    QString espeakDir;
    QString lexicon;
    QStringList ruleFsts;
};
