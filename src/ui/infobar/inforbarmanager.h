#ifndef InforBarManager_H
#define InforBarManager_H

#include <QObject>
#include <QPropertyAnimation>
#include <QMap>
#include "inforbar.h"


// @brief 按父窗口把提示条依次叠放；各条高度可以不同，可按任意顺序关闭。
class InforBarManager : public QObject
{
    Q_OBJECT
public:
    static QMap<InforBarPosition, InforBarManager*> managers;

    QMap<QWidget*, QList<InforBar*>> m_inforBars;
    int m_spacing;
    int m_margin;


public:
    InforBarManager();

    template <typename T>
    static void registerManager(InforBarPosition position){
        static_assert (std::is_base_of<InforBarManager, T>::value,  "T must be derived from InfoBarManager");
        InforBarManager* obj = managers.value(position);
        if(!obj){
            obj = static_cast<T*>(T::instance());
            managers.insert(position, obj);
        }
    }

    void add(InforBar* inforBar);
    void remove(InforBar* inforBar);
    static InforBarManager* make(InforBarPosition postion);

protected:
    bool eventFilter(QObject* obj, QEvent* e) override;

private:
    void reflow(QWidget* parent);
    void closeOverflow(QWidget* parent);
    void moveBar(InforBar* inforBar, const QPoint& from, const QPoint& to);
    virtual QPoint pos(InforBar* inforBar, const QSize& parentSize = QSize()) const;
    virtual QPoint slideStartPos(InforBar* inforBar) const;
};


#endif // InforBarManager_H
