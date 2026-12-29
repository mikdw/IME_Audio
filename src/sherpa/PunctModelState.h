#pragma once
#include <atomic>

// @brief 标点模型文件的状态：坏没坏、是不是正在装，据此决定要不要下载、要不要提示。
//        自己和听对方说话两条通道共用同一份文件，加载在各自的工作线程，所以是原子的。不依赖 sherpa，便于单测
class PunctModelState {
public:
    // 点了一个识别模型，要不要下载标点模型。坏了的一定重下，不管点的模型用不用它、文件还在不在：
    // 用到它的可能是听对方说话那条通道，不能为了重下就让用户改自己的识别语言
    bool needsDownload(bool usedByModel, bool installed) const
    {
        return !m_installing && (m_broken || (usedByModel && !installed));
    }

    bool isBroken() const { return m_broken; }

    void installStarted() { m_installing = true; }

    // 没装成就还算坏的，用户再点才会再下
    void installFinished(bool ok)
    {
        if (ok) m_broken = false;
        m_installing = false;
    }

    // 返回要不要提示：两条通道、每次重新加载都会碰到同一份坏文件，只提示一次
    bool loadFinished(bool ok)
    {
        const bool wasBroken = m_broken.exchange(!ok);
        return !ok && !wasBroken;
    }

private:
    std::atomic<bool> m_broken{ false };
    std::atomic<bool> m_installing{ false };   // 正在下载或解压
};
