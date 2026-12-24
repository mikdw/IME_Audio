#pragma once
#include <QListView>
#include <QPersistentModelIndex>

// @brief 实时转录页和悬浮窗历史共用的列表：停在末尾就跟随新句子；往上翻看时，新句子、补上来的译文、
// 改尺寸、换字号都不挪动眼前那一行。「在不在末尾」一直记着，只有用户自己滚动才会改变
class TranscriptListView : public QListView
{
    Q_OBJECT
public:
    explicit TranscriptListView(QWidget* parent = nullptr);

    void setModel(QAbstractItemModel* model) override;

    bool followsEnd() const { return m_follow; }
    void followEnd();   // 滚到末尾并开始跟随
    // 就地编辑期间不跟随，免得正在改的那一行被卷走；解除后等下一次变化再跟，不当场滚动
    void setHeld(bool held);
    void reveal(const QModelIndex& index);   // 把这一行滚进视野，不算用户滚动
    void relayout();

signals:
    void scrolledByUser();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    bool atEnd() const;
    void remember();
    void rememberAnchor();
    void restorePosition();
    void noticeEnd();

    bool m_follow = true;
    bool m_held = false;
    bool m_restoring = false;         // 重排过程中的滚动不是用户翻的，不记
    QPersistentModelIndex m_anchor;   // 视口顶上那一行，和它顶边相对视口的偏移
    int m_anchorTop = 0;
    QList<QMetaObject::Connection> m_modelConnections;
};
