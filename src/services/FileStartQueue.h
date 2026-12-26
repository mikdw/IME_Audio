#pragma once
#include <QList>
#include <QPersistentModelIndex>
#include <utility>

// @brief 等着开始转录的任务。开始前要先核对翻译模型，听写期间也不能转，这两段时间里要转的都先记在这里。
// 等待时列表还能增删，所以记的是持久索引，取走时才换成行号
class FileStartQueue {
public:
    // 同一个任务只排一次：转两遍会把文字接成两份
    void add(const QPersistentModelIndex& task)
    {
        if (!m_tasks.contains(task)) m_tasks << task;
    }
    // 现在可以去核对、准备开始时返回 true，核对完要调用 finishCheck。
    // 已经在核对时返回 false：新加的跟着那一次一起开始
    bool beginCheck()
    {
        if (m_dictating || m_checking || m_tasks.isEmpty()) return false;
        m_checking = true;
        return true;
    }
    // 取走这次要转的行，删掉的不算。核对期间开始了听写就都留着，听写结束后重新核对
    QList<int> finishCheck()
    {
        m_checking = false;
        if (m_dictating) return {};
        QList<int> rows;
        for (const QPersistentModelIndex& task : std::exchange(m_tasks, {}))
            if (task.isValid()) rows << task.row();
        return rows;
    }

    void setDictating(bool dictating) { m_dictating = dictating; }

private:
    QList<QPersistentModelIndex> m_tasks;
    bool m_checking = false;
    bool m_dictating = false;
};
