#pragma once
#include "config/AppConfig.h"

// @brief 一批文件用哪个识别模型：转出第一段后就定下来，中途改设置、模型下载完都不换；在那之前每个文件都按当时的设置，
// 所选模型加载不了时用户改选别的还来得及
class FileRunModel {
public:
    // 每个文件开始时调用，返回这个文件要用的识别设置。local：按本地识别开始；云端识别没有模型可定
    const SherpaConfig& startFile(const SherpaConfig& current, bool local)
    {
        if (!m_settled) m_config = current;
        m_local = local;
        m_loadFailed = false;
        return m_config;
    }
    // 显卡版加载失败时旧模型还留着，转得出结果，但那不是用户选的，不能就此定下
    void loadFailed() { m_loadFailed = true; }
    // done = 当前文件已转出的段数；0 表示刚要求加载模型，之前的失败与这次无关
    void progress(int done)
    {
        if (done == 0) m_loadFailed = false;
        else if (m_local && !m_loadFailed) m_settled = true;
    }

    // 已定下：不用再加载。所选模型可能中途才下载完，重新加载会换掉正在用的
    bool settled() const { return m_settled; }
    bool local() const { return m_local; }

private:
    SherpaConfig m_config;
    bool m_settled = false;
    bool m_local = false;
    bool m_loadFailed = false;
};
