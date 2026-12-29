#pragma once
#include <string>

// 最近一次创建引擎时收到的文件路径
struct FakeTtsFiles {
    std::string model, tokens, dataDir, lexicon, ruleFsts;
};
FakeTtsFiles lastFakeTtsFiles();
