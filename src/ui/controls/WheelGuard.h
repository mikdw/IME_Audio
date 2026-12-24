#pragma once
#include <QEvent>
#include <QWidget>

// @brief 滚轮保护：控件不响应滚轮，把事件让给外层去滚动页面。
// 用在一改就影响全局的下拉框 / 数字框上（如界面字体），避免翻页时指针划过就把设置改了
class WheelGuard : public QObject
{
public:
    explicit WheelGuard(QWidget* target) : QObject(target)
    {
        target->setFocusPolicy(Qt::StrongFocus);   // 默认的 WheelFocus 会让翻页时焦点跟着指针跑
        target->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        if (event->type() != QEvent::Wheel) return false;
        event->ignore();
        return true;
    }
};
