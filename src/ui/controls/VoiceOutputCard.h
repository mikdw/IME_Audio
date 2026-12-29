#pragma once
#include <QByteArray>
#include <QFrame>
#include <QList>
#include <QSet>
#include <vector>
#include "ui/models/TranscriptLineModel.h"

class AnimatedCheckBox;
class QAudioSink;
class QBuffer;
class QComboBox;
class QDoubleSpinBox;
class QGridLayout;
class QLabel;
class QNetworkAccessManager;
class QPushButton;
class QTimer;
class ModelComboBox;
class SherpaTtsEngine;
class TtsVoiceInstaller;
struct TtsVoice;

// @brief
// 语音设置页的"语音输出"卡片：按语言选音色，把听写译文或试听示例句读到指定的播放设备。
// 设备选虚拟声卡的输入端（如 CABLE Input）时，通话对方就能听到。
class VoiceOutputCard : public QFrame {
    Q_OBJECT
public:
    explicit VoiceOutputCard(QWidget* parent = nullptr);

    void setServices(QNetworkAccessManager* networkManager, QComboBox* deviceCombo);
    void setCallDevice(const QString& name);
    bool isVoiceReady() const;
    bool isActive() const;

    QGridLayout* grid() const { return m_grid; }
    void setVoiceLanguage(const QString& code);
    void speakTranslation(quint64 seq, const QString& source, const QString& translation);
    // 读一段手动输入的文字，与自动朗读开关无关，排在正在播的内容之后
    // languageCode 非空时用该语言已下载的音色
    void speakText(const QString& text, const QString& languageCode = {});

signals:
    void errorOccurred(const QString& title, const QString& cause = {});
    void activeChanged(bool active);
    void voiceStateChanged(quint64 seq, VoiceState state);

protected:
    void changeEvent(QEvent* event) override;

private:
    void setupUi();
    void retranslateUi();
    void loadSettings();
    void saveSettings() const;

    void fillVoices();
    void refreshDevices();
    void updateVoiceState();
    int currentVoiceIndex() const;
    // 文件在，而且没有发现坏了
    bool isVoiceUsable(const QString& id) const;
    QString voiceLabel(const TtsVoice& voice) const;

    void speak(const QString& text, qint64 tag = -1, QString id = {});
    void stop();
    void setPreviewing(bool on);
    void onSynthesized(qint64 tag, const std::vector<float>& samples, int sampleRate, int speakerCount);
    void playNext();
    void releaseSink();
    void fail(const QString& cause, qint64 tag = -1);
    void onVoiceDamaged(qint64 tag, const QString& modelDir);
    void markVoice(const QString& id, bool damaged);

    SherpaTtsEngine* m_engine = nullptr;
    TtsVoiceInstaller* m_installer = nullptr;

    QGridLayout* m_grid = nullptr;
    QString m_voiceLanguage;
    QString m_callDevice;
    QLabel* m_titleLabel = nullptr;
    QLabel* m_engineLabel = nullptr;
    QComboBox* m_engineCombo = nullptr;
    QLabel* m_voiceLabel = nullptr;
    QLabel* m_speedLabel = nullptr;
    QLabel* m_hintLabel = nullptr;
    QLabel* m_statusLabel = nullptr;
    ModelComboBox* m_voice = nullptr;
    int m_downloadPercent = -1;
    QDoubleSpinBox* m_speed = nullptr;
    QComboBox* m_device = nullptr;
    QPushButton* m_previewBtn = nullptr;
    AnimatedCheckBox* m_autoCheck = nullptr;

    struct Audio {
        std::vector<float> samples;
        int sampleRate = 0;
        qint64 tag = -1;
    };
    QSet<qint64> m_pendingTags;     // 已交给合成、还没播完的句子
    qint64 m_playingTag = -1;
    qint64 m_nextManualTag = qint64(1) << 62;   // 与句子序号错开，状态列不会认错行
    bool m_streaming = false;       // 当前这句还有后续音频没合成完
    QTimer* m_idleTimer = nullptr;
    QList<Audio> m_playQueue;
    QAudioSink* m_sink = nullptr;
    QBuffer* m_buffer = nullptr;
    bool m_loading = false;
    bool m_previewing = false;
};
