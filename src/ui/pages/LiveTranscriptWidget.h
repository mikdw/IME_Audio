#pragma once
#include <QDateTime>
#include <QList>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QWidget>
#include "ui/controls/AnimatedCheckbox.h"
#include <memory>


class HoverMenuButton;
class LiveCaptionModel;
class QAction;
class QCheckBox;
class QComboBox;
class QHBoxLayout;
class QLineEdit;
class QMenu;
class RevealHandle;
class QFrame;
class QLabel;
class QPlainTextEdit;
class TranscriptListView;
class QPushButton;
class QTimer;
class TranscriptLineDelegate;
class TranscriptLineModel;
class TranscriptStore;
enum class VoiceState;

// @brief 实时转录页
class LiveTranscriptWidget : public QWidget
{
    Q_OBJECT
public:
    struct LanguageChoice {
        QString text;
        QString key;
    };

    // Single：只有听写；ListenOnly：一栏，显示对方说的话；Dual：左栏听对方，右栏我说
    enum class Mode { Single, ListenOnly, Dual };
    void setMode(Mode mode);
    Mode mode() const { return m_mode; }
    void setListenDevices(const QStringList& devices, const QString& current);
    QString listenDevice() const;
    // 对方说的句子，总是进左栏
    void appendListenPending(quint64 seq, const QString& sourceText);
    void completeListenPending(quint64 seq, const QString& sourceText, const QString& finalText);
    void appendListenResult(const QString& text);

    // 两条通道的字幕模型，列表下方的“正在说的话”从这里取；它只用来显示，不进稿子
    void setCaptionModels(LiveCaptionModel* dictation, LiveCaptionModel* listen);
    // 正在转录的内容落在哪个稿子里：双栏时是听对方那一栏，否则就是页面上这一栏
    TranscriptLineModel* activeModel() const;
    // “自动监听”开关，读写与锁定由宿主绑定到设置
    QCheckBox* autoListenCheckBox() const { return m_autoListenCheck; }

    explicit LiveTranscriptWidget(QWidget* parent = nullptr);
    // 最后一句的时间（hh:mm:ss），空稿子返回空串
    QString lastLineTime() const;
    // 有没存的改动就马上写盘
    void flushSave();
    ~LiveTranscriptWidget() override;

    void setLanguagePair(const QString& source, const QString& target);
    void setSourceChoices(const QList<LanguageChoice>& choices, const QString& currentKey);
    void setTargetChoices(const QList<LanguageChoice>& choices, const QString& currentKey);
    void setTranslationEnabled(bool enabled);
    // 自动识别语言模式的组合（en / tl / hi），空串 = 普通模式。只改显示：语言、翻译开关等设置原样留着
    void setAutoLanguage(const QString& pair);
    // 自动模式的模型下载到百分之几，写在语言按钮上；-1 = 没有在下载
    void setAutoDownloadProgress(int percent);
    // 识别语言按钮弹出的菜单：最上面是自动识别的三个组合，下面是普通语言，整个菜单单选
    void fillSourceMenu(QMenu& menu);

    // 原文（左栏），译文（右栏）
    void appendUtterance(const QString& text, const QString& translation = {},
                         const QDateTime& time = QDateTime::currentDateTime());
    
    // 要翻译的句子：识别出来先放原文（左栏，右栏先空着），译文好了再补。
    // language：自动识别语言模式下这一句的语言代码，显示成原文前的小标签
    void appendPending(quint64 seq, const QString& sourceText, const QString& language = {});
    void completePending(quint64 seq, const QString& sourceText, const QString& finalText,
                         const QString& language = {});
    // 语音输出开着时右侧多一列，逐句显示朗读进度
    void setVoiceColumnVisible(bool visible);
    void setVoiceState(quint64 seq, VoiceState state);
    // 把这一句（有译文取译文）填进底部输入框，改完再读
    void editThenSpeak(int row);
    // 宿主告知录音是否进行中，用来切换"开始/停止"按钮
    void setRecording(bool recording);

    bool injectToForeground() const;
    void setInjectToForeground(bool on);
    // 同时输入到前台
    QCheckBox* injectCheckBox() const { return m_injectCheck; }

    // 指定自动保存文件：立刻恢复上次稿子，内容变化约 2 秒后合并写入，退出前再写一次，清空时删除；不调用则不保存
    void setSessionFile(const QString& path);
    // 排列方式存在这个 ini 里，没存过时用上下排列；不调用则为左右排列且不保存
    void setSettingsFile(const QString& path);

signals:
    void startRequested();
    void stopRequested();
    void swapLanguagesRequested();
    void sourceLanguageChosen(const QString& key);
    void autoLanguageChosen(const QString& pair);
    void targetLanguageChosen(const QString& key);
    // title/cause 为中文，由宿主统一弹出
    void errorOccurred(const QString& title, const QString& cause);
    void injectToggled(bool on);
    // 底部输入框里手动输入、要求读出来的文字
    // targetKey 为空表示原样读，否则先译成该语言
    void speakRequested(const QString& text, const QString& targetKey);
    void listenDeviceChosen(const QString& device);
    // 复制成功的提示，title 为中文，由宿主用全局的信息条（InforBar）弹出，和其它通知一致
    void copied(const QString& title);

protected:
    void changeEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void setupUi();
    QWidget* createPanes();
    void applyLayoutMode();
    TranscriptLineModel* dictationModel() const;
    void retranslateUi();
    void updateButtons();
    void refreshSwapIcon();
    QWidget* createSpeakPanel();
    void setSpeakPanelOpen(bool open);
    void submitSpeakText();
    void updateSpeakPlaceholder();
    void fillSpeakTargets();
    void positionLanguagePill();
    void updateLiveTails();
    void updateLanguageLabels();
    void updateCopyButtonWidth();
    void pickSourceLanguage();
    void pickTargetLanguage();
    QString chooseLanguage(QWidget* anchor, const QList<LanguageChoice>& choices, const QString& currentKey);
    // 复制：有选中行只复制选中行，没选中复制全部；原文、译文各一份，互不混在一起
    void copyOriginal();
    void copyTranslation();
    void copySide(bool translation, const QString& text);
    QList<int> selectedRowList() const;
    // 双击某一侧：在原位叠一个编辑框修正文字，Enter / 失去焦点提交，Esc 放弃
    void beginEdit(int row, bool translation);
    void endEdit(bool commit);
    // 列表重排之后，让编辑框回到它那一行上
    void placeEditor();
    void exportText();
    void scheduleSave();
    void clearAll();
    void confirmClear();
    bool withTime() const;

    QPushButton* m_toggleBtn = nullptr;
    AnimatedCheckBox* m_injectCheck = nullptr;
    AnimatedCheckBox* m_autoListenCheck = nullptr;
    QLabel* m_listTail = nullptr;    // 两栏各自下方的“正在说的话”
    QLabel* m_mineTail = nullptr;
    // 顶栏放不下时分行：语言胶囊挪到第二行；两侧按钮也挤时时间戳跟着下去；还挤就把右侧按钮单列一行
    QHBoxLayout* m_bar = nullptr;
    QHBoxLayout* m_buttonRow = nullptr;
    QHBoxLayout* m_secondRow = nullptr;
    QWidget* m_pillRow = nullptr;    // 第二行里给胶囊占位
    QPointer<LiveCaptionModel> m_dictationCaption;
    QPointer<LiveCaptionModel> m_listenCaption;
    AnimatedCheckBox* m_timestampCheck = nullptr;
    QComboBox* m_layoutCombo = nullptr;
    RevealHandle* m_speakHandle = nullptr;
    QWidget* m_speakPanel = nullptr;
    QLineEdit* m_speakEdit = nullptr;
    QPushButton* m_speakBtn = nullptr;
    QComboBox* m_speakTargetCombo = nullptr;
    bool m_translationEnabled = true;
    QString m_autoPair;
    int m_autoDownload = -1;
    // 胶囊两端的按钮和相关提示：普通模式与自动模式的不同都在这里
    void applyLanguageControls();
    QString autoPairName() const;
    QString m_settingsFile;
    QFrame* m_langPill = nullptr;
    QPushButton* m_sourceBtn = nullptr;
    QPushButton* m_swapBtn = nullptr;
    QPushButton* m_targetBtn = nullptr;
    QList<LanguageChoice> m_sourceChoices;
    QString m_sourceKey;
    QList<LanguageChoice> m_targetChoices;
    QString m_targetKey;
    QString m_sourceName;   // 语言按钮上显示的名称，字号变化时要按新宽度重新省略
    QString m_targetName;
    // 顶栏右侧的「复制」：点按钮复制原文，悬停弹出原文/译文两项；名字和菜单项随选中行数更新
    HoverMenuButton* m_copyBtn = nullptr;
    QAction* m_copyOriginalAction = nullptr;
    QAction* m_copyTranslationAction = nullptr;
    QPushButton* m_exportBtn = nullptr;
    QPushButton* m_clearBtn = nullptr;
    TranscriptListView* m_list = nullptr;
    Mode m_mode = Mode::Single;
    // m_list / m_model 是左栏（对方说，会保存）；m_mine* 是翻译打开后我说的话
    QWidget* m_listPane = nullptr;
    QWidget* m_minePane = nullptr;
    QLabel* m_mineTitle = nullptr;
    QLabel* m_listenTitle = nullptr;
    TranscriptListView* m_mineList = nullptr;
    TranscriptLineModel* m_mineModel = nullptr;
    TranscriptLineDelegate* m_mineDelegate = nullptr;
    QComboBox* m_listenCombo = nullptr;
    QString m_listenShownText;
    bool m_listenShownValid = false;
    QLabel* m_placeholder = nullptr;
    TranscriptLineModel* m_model = nullptr;
    TranscriptLineDelegate* m_delegate = nullptr;
    std::unique_ptr<TranscriptStore> m_store;
    QTimer* m_saveTimer = nullptr;
    QPlainTextEdit* m_editor = nullptr;
    QPersistentModelIndex m_editIndex;
    bool m_editTranslation = false;

    bool m_recording = false;
    bool m_dirty = false;     
    bool m_saveFailed = false;   // 已经提示过没存成
    bool m_restoring = false; 
};
