#pragma once
#include <QString>
#include <algorithm>

#include "config/AppConfig.h"

// @brief 识别器对一句话返回空时，用实时字幕的流式文字顶上的判定。纯逻辑，便于单测。
namespace StreamFallback {

// Gemini 按提示词对纯噪音返回空串，是有意的；文件转录没有流式文字。
// autoPair 是自动识别语言模式的组合：实时字幕只认得出一种语言，外语组合下顶上来的文字不可信，只有中英组合可用
inline bool allowed(AsrBackendKind backend, bool fileMode, const QString& autoPair = {})
{
    return !fileMode && backend != AsrBackendKind::Gemini
        && (autoPair.isEmpty() || autoPair == QLatin1String("en"));
}

// 只有标点、符号也算空
inline bool hasContent(const QString& text)
{
    return std::any_of(text.begin(), text.end(), [](QChar c) { return c.isLetterOrNumber(); });
}

// 至少两个词或两个中日韩字，单个词多半是噪声里蹦出来的
inline bool usable(const QString& text)
{
    int units = 0;
    bool inWord = false;
    for (const QChar c : text) {
        const ushort u = c.unicode();
        const bool cjk = (u >= 0x3040 && u <= 0x30FF) || (u >= 0x3400 && u <= 0x9FFF)
                         || (u >= 0xAC00 && u <= 0xD7AF) || (u >= 0xF900 && u <= 0xFAFF);
        if (cjk) {
            ++units;
            inWord = false;
        } else if (c.isLetterOrNumber() || c.isMark()) {
            if (!inWord) ++units;
            inWord = true;
        } else if (c != QLatin1Char('\'')) {
            inWord = false;
        }
    }
    return units >= 2;
}

}
