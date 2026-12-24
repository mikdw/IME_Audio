#ifndef MYINFORBAR_H
#define MYINFORBAR_H

#include <QWidget>

#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QPropertyAnimation>
#include <QTimer>
#include <QPainter>
#include <QStyle>
#include <QGraphicsOpacityEffect>
#include "appleshadoweffect.h"

enum  InforBarPosition {
   I_TOP,
   I_BOTTOM,
   I_TOP_LEFT,
   I_TOP_RIGHT,
   I_BOTTOM_LEFT,
   I_BOTTOM_RIGHT,
   I_NONE
};

class InforBarManager;
class QTextLayout;

// @brief 页面内的浮动提示条：文字自动换行，错误与警告停留更久，鼠标停在上面时不消失。
class InforBar : public QFrame {
    Q_OBJECT
    Q_PROPERTY(qreal opacity READ getOpacity WRITE setOpacity)
public:
    enum InforBarType { Info, Success, Warning, Error };
    enum InforCondition { Show, Hide };

    InforBar(const QString& title,
            const QString& content,
            InforBarType type,
            InforBarPosition position,
            Qt::Orientation orient = Qt::Horizontal,
            int duration = 3000,
            bool isClosable= true,
            QWidget* parent = nullptr)
        : QFrame(parent),
          m_title(title),
          m_content(content),
          m_type(type),
          m_position(position),
          m_orient(orient),
          m_duration(duration),
          m_isClosable(isClosable),
          m_opacity(1)
    {
        if (parent == nullptr)
        {
            setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
            setAttribute(Qt::WA_TranslucentBackground);
        }
        initUI();
        initEffect();
        initAnimation();
    }

    ~InforBar() override;

    // 一般提示一闪而过即可；错误和警告要读得完
    static constexpr int kBriefMs = 1000;
    static constexpr int kImportantMs = 8000;
    static int durationFor(InforBarType type);
    // 测试用短时长，免得等上好几秒
    static void setDurationsForTest(int briefMs, int importantMs);

    int duration() const { return m_duration; }
    // 每一行文字在控件内的位置
    QList<QRectF> lineRects() const;
    // 按父窗口当前大小重新换行、定尺寸（位置由 InforBarManager 管）
    void relayout();
    // 从头计时；正在淡出的也恢复显示
    void restartTimer();

    // 相同的提示还在时不再叠一条，只重新计时并返回原来那条
    static InforBar* newInforBar(const QString& title,const QString& content,
                                 InforBarType type, InforBarPosition position,QWidget* parent = nullptr);

    static InforBar* info(const QString& title, const QString& content,  InforBarPosition position,QWidget* parent = nullptr) {
        return newInforBar(title, content, InforBarType::Info, position, parent);
    }

    static InforBar* success(const QString& title, const QString& content,  InforBarPosition position,QWidget* parent = nullptr) {
        return newInforBar(title, content, InforBarType::Success, position, parent);
    }

    static InforBar* warning(const QString& title, const QString& content,  InforBarPosition position,QWidget* parent = nullptr) {
        return newInforBar(title, content, InforBarType::Warning, position, parent);
    }

    static InforBar* error(const QString& title, const QString& content,  InforBarPosition position,QWidget* parent = nullptr) {
        return newInforBar(title, content, InforBarType::Error, position, parent);
    }


private:
    void initUI() ;
    void initEffect();
    void initAnimation();
    void __fadeOut();
    void __fadeIn();
    QFont textFont() const;
    QString fullText() const;
    void trimText(qreal width, qreal maxHeight);
    qreal textLeft() const;
    // 按给定宽度排版，返回文字总高度；naturalWidth 带回最长一行的实际宽度
    qreal layoutText(QTextLayout& layout, qreal width, qreal* naturalWidth = nullptr) const;
    QString m_text;   // 实际显示的文字：换行符已换成行分隔符，太长时截短过

    void setColor(const QColor color);
    void setIcon(const QIcon icon);
    qreal getOpacity()const { return m_opacity; };
    void setOpacity(qreal opacity) { m_opacity = opacity; update(); };

protected:
    void paintEvent(QPaintEvent *) override;
    void showEvent(QShowEvent*event) override;
    void hideEvent(QHideEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

signals:
    void closeSignal();

private:
    InforBarType m_type;
    InforCondition m_condition = Show;
    QTimer* m_timer = nullptr;
    bool m_hovered = false;
    bool m_closed = false;
    static QList<InforBar*> s_live;   // 尚未关闭的提示条，查重用
    static int s_briefMs;
    static int s_importantMs;

    QString m_title;
    QString m_content;
    QIcon m_icon;
    QColor m_color;
    InforBarPosition m_position;
    Qt::Orientation m_orient;
    int m_duration;
    bool m_isClosable;
    AppleShadowEffect* m_shadow_effect;
    QGraphicsOpacityEffect* m_opacity_effect;
    QPropertyAnimation* m_animation;
    QPropertyAnimation* m_opacity_animation;
    qreal m_opacity;

    QPixmap m_cache;

    int m_icoSize = 18;
    int m_margin = 10;
    int m_iconSpacing = 10;
};


#endif // MYInforBar_H
