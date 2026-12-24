#pragma once
#include <QEvent>
#include <QWidget>

// @brief 滚轮保护：控件没有焦点时不响应滚轮，把事件让给外层去滚动页面。
// 用在一改就影响全局的下拉框 / 数字框上（如界面字体），避免翻页时指针划过就把设置改了
class WheelGuard : public QObject
{
public:
    explicit WheelGuard(QWidget* target) : QObject(target)
    {
        // 默认的 WheelFocus 会让滚轮本身就能拿到焦点，等于没有保护
        target->setFocusPolicy(Qt::StrongFocus);
        target->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() != QEvent::Wheel || static_cast<QWidget*>(watched)->hasFocus()) return false;
        event->ignore();
        return true;
    }
};
