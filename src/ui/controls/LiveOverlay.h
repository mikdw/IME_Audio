#pragma once
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QPoint>
#include <QPointer>
#include <QRectF>
#include <QScreen>
#include <QTextDocument>
#include <QTimer>
#include <QVector>
#include <QWidget>
#include <optional>

class LiveCaptionModel;
class OverlayHistoryView;
class TranscriptLineModel;

// @brief 悬浮窗：置顶且不抢焦点。无字幕时是一颗频谱胶囊，说话时变形为字幕卡片；
// 拖卡片的边或角放大后显示带滚动条的完整历史
class LiveOverlay : public QWidget
{
    Q_OBJECT
public:
    enum State { Loading, Listening, Paused, Transcribe, Resting };
    enum class Theme { Dark, Gray, Light };

    explicit LiveOverlay(QWidget *parent = nullptr);

    // 眼下画出来的样子：暂停盖过流程状态；录音结束后放大着的是静止样子
    State state() const;
    void setTheme(Theme theme);
    void setCaptionFontSize(int pt);
    // 字幕位置：屏幕可用区域里的比例坐标，含义见 CaptionPlacement.h；拖动手柄松手或双击手柄时发 placementChanged
    void setPlacement(const QPointF& placement);
    QPointF placement() const { return m_placement; }
    // 卡片贴屏幕上沿（向下长）还是下沿（向上长），由位置决定
    bool atTop() const { return m_atTop; }

    void setCaptionModel(LiveCaptionModel *model);
    bool hasCaption() const;
    // 放大后列出的历史，和实时转录页是同一个模型
    void setHistoryModel(TranscriptLineModel *model);

    // 小于这个尺寸就回到自动大小的小卡片
    static constexpr int kMinEnlargedW = 320, kMinEnlargedH = 180;
    // 用户拖出来的卡片大小（逻辑像素），空 = 自动大小。显示时再按当前屏幕夹一遍，存的值不动
    void setUserSize(const QSize& size);
    QSize userSize() const { return m_userSize; }
    bool isEnlarged() const { return !m_userSize.isEmpty(); }
    // 没在录音时暂停按钮点了没用，画淡
    void setPauseEnabled(bool enabled);

    QRectF cardRect() const;
    QSizeF targetCardSize() const { return QSizeF(m_targetW, m_targetH); }
    bool isSettled() const;
    qreal buttonOpacity() const { return m_btnOpacity; }

    bool userHidden() const { return m_userHidden; }
    void setHideButtonEnabled(bool enabled) { m_hideButtonEnabled = enabled; }
    void restoreFromUserHide();
    QRectF hideButtonRect() const { return buttonRect(Btn::Hide); }
    QRectF dragButtonRect() const { return buttonRect(Btn::Drag); }
    QRectF pauseButtonRect() const { return buttonRect(Btn::Pause); }
    bool buttonsAreVertical() const { return buttonsVertical(); }

public slots:
    void setSpectrumLevels(const QVector<float>& bands);
    void setLevel(float normalizedLevel);
    void setLoading();
    void setListening();
    void setTranscribe();
    // 录音器暂停与否。只有恢复或新一轮录音能解除，流程状态怎么走都不动它
    void setPaused(bool paused = true);
    // 录音结束：不再算暂停，小卡片照常收起
    void endRecording();
    // 录音结束后因为指令条还留着的卡片
    void setResting();
    void showOnScreen();
    void hideOverlay();
    // 留住悬浮窗：期间的隐藏请求先记下，放开时才执行。指令条显示时用，两者一起消失
    void setHideHeld(bool held);
    void hideTimerStart();
    void hideTimerStop();
    void onVoiceStarted();
    void onVoiceStopped();

signals:
    void placementChanged(const QPointF& placement);
    // 用户拖边角改了大小，或双击回到自动大小（空）
    void userSizeChanged(const QSize& size);
    void pauseClicked();
    void hiddenByUser();

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    enum class Icon { None, Play, Pause };

    void setState(State s);
    qreal shownLevel() const;
    void tick();
    void relayoutCaption();
    void relayoutEnlarged();
    // 放大状态（含正在拖边角）：卡片尺寸直接到位、不做动画，里面是历史列表
    bool enlargedLayout() const { return m_resizing || isEnlarged(); }
    void applySizeNow();
    void applyStyle();
    QFont captionFont() const;
    QSize maxCardSize(const QScreen *screen) const;
    QSize clampedUserSize() const;
    qreal liveTextHeight(qreal cardHeight) const;
    QRectF historyRect() const;
    QRect liveStripRect() const;
    void syncHistoryView();
    Qt::Edges edgesAt(const QPointF &pos) const;
    void beginResize();
    void resizeTo(const QPointF &global);
    void endResize();
    void updateCursor(const QPointF &pos);
    void positionOnScreen();
    QScreen *targetScreen() const;
    void paintCard(QPainter &p, const QPointF &center, qreal opacity) const;
    void paintPillBars(QPainter &p, qreal opacity) const;
    void paintCaptionContent(QPainter &p, const QRectF &card, qreal opacity) const;
    void paintBarsRow(QPainter &p, const QRectF &card) const;
    void paintDots(QPainter &p, const QPointF &center, const QColor &color, qreal opacity) const;
    void paintIcon(QPainter &p, const QPointF &center) const;

    enum class Btn { None, Hide, Drag, Pause };
    QVector<Btn> buttons() const;
    bool buttonsVertical() const;
    QRectF buttonRect(Btn b) const;
    Btn buttonAt(const QPointF &pos) const;
    void paintButtons(QPainter &p) const;
    QImage buttonIcon(Btn b, const QColor &color, int px) const;
    void updateInputMask();

    State m_state = Loading;
    Theme m_theme = Theme::Dark;
    qreal m_fontPt = 12;
    bool m_atTop = false;
    qreal m_topInset = 30.0;
    QRectF m_cardAbs;   // 卡片当前的精确矩形（屏幕坐标，不取整）
    QRectF m_winCard;   // 窗口要装下的卡片范围，显示期间只扩不缩；隐藏或位置变了就清空
    QPointF m_placement{ 0.5, 1.0 };
    qreal m_level = 0.0;
    QVector<float> m_levels;

    QVector<qreal> m_barEnergy;
    qreal m_smoothedLevel = 0.0;
    qreal m_scale = 0.7;
    qreal m_loadingOpacity = 1.0;
    qreal m_transcribeOpacity = 0.0;
    qreal m_spectrumOpacity = 0.0;
    qreal m_dotsMs = 0.0;
    Icon m_icon = Icon::None;
    qreal m_iconOpacity = 0.0;
    qreal m_iconHoldSec = 0.0;

    QTimer *m_animTimer = nullptr;
    QElapsedTimer m_clock;
    QTimer *m_idleFadeTimer = nullptr;
    bool m_hideHeld = false;
    bool m_hideDeferred = false;

    bool m_hover = false;
    qreal m_btnOpacity = 0.0;
    Btn m_hoverBtn = Btn::None;
    Btn m_pressBtn = Btn::None;
    bool m_dragging = false;
    QPoint m_dragStartGlobal, m_dragStartCenter;   // 起拖时的鼠标位置、卡片中心（都是屏幕坐标）
    bool m_paused = false;
    bool m_ended = false;   // 录音已结束
    bool m_pauseEnabled = true;
    QSize m_userSize;
    Qt::Edges m_edges;               // 按在哪条边/角上
    bool m_resizing = false;
    QPointF m_resizePress;           // 按下时的鼠标位置（屏幕坐标）
    QRectF m_resizeStart, m_resizeRect;   // 起拖时、拖动中的卡片矩形（屏幕坐标）
    OverlayHistoryView *m_history = nullptr;
    QPointer<TranscriptLineModel> m_historyModel;
    qreal m_liveLineH = 20;
    bool m_userHidden = false;
    bool m_hideButtonEnabled = true;
    QRect m_lastMaskRect;
    mutable QHash<QString, QImage> m_iconCache;

    QPointer<QScreen> m_screen;
    QPointer<LiveCaptionModel> m_caption;
    QTextDocument m_doc;
    qreal m_targetW = 120, m_targetH = 60;
    qreal m_cardW = 120, m_cardH = 60;
    qreal m_targetScroll = 0, m_scroll = 0;
    qreal m_capT = 0;
};
