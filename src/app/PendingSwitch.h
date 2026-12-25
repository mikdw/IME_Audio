#pragma once
#include <functional>
#include <utility>

// @brief 录音中要求的切换（语言、设备等）：等这一轮收尾再做，做完决定要不要接着录。
// 只留最后一次要求。用户自己按过停止的，之后不管又换了什么都不能自动录起来。
class PendingSwitch {
public:
    struct Todo {
        std::function<void()> apply;
        bool resume = false;        // 做完接着录
        bool interrupted = false;   // 正在录却不接着录，要告诉用户
    };

    // stopping：提要求时是否已经在收尾。在收尾而前面没有别的切换，就是用户自己按的停止
    void request(std::function<void()> apply, bool stopping, bool resume)
    {
        if (!m_apply) m_wasRecording = !stopping;
        m_apply = std::move(apply);
        m_resume = resume;
    }

    bool pending() const { return static_cast<bool>(m_apply); }

    // 等待期间用户按了停止：切换照做，但不再接着录，也不用提示“已停止”
    void userStopped() { m_wasRecording = false; }

    Todo take()
    {
        Todo todo{ std::move(m_apply), m_wasRecording && m_resume, m_wasRecording && !m_resume };
        m_apply = nullptr;
        return todo;
    }

private:
    std::function<void()> m_apply;
    bool m_wasRecording = false;
    bool m_resume = false;
};
