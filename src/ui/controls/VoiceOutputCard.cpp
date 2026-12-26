#include "VoiceOutputCard.h"
#include "ui/controls/UiFont.h"
#include "ModelComboBox.h"
#include "config/ConfigManager.h"
#include "services/tts/PcmConvert.h"
#include "services/tts/SherpaTtsEngine.h"
#include "services/tts/TtsVoiceInstaller.h"
#include "sherpa/LanguageCatalog.h"
#include "ui/controls/AnimatedCheckbox.h"
#include "utils/Logger.h"

#include <QAudioDevice>
#include <QAudioSink>
#include <QBuffer>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMediaDevices>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>

namespace {
// 合成模型加载后占几百 MB，久不朗读就还给系统
constexpr int kModelIdleMs = 5 * 60 * 1000;
}

VoiceOutputCard::VoiceOutputCard(QWidget* parent) : QFrame(parent)
{
    setupUi();
}

void VoiceOutputCard::setupUi()
{
    // 边距和间距与 MainWin.ui 里的其它卡片一致
    m_grid = new QGridLayout(this);
    m_grid->setContentsMargins(15, 12, 15, 12);
    m_grid->setHorizontalSpacing(15);
    m_grid->setVerticalSpacing(10);
    m_grid->setColumnStretch(1, 1);
    m_grid->setColumnStretch(3, 1);

    m_titleLabel = new QLabel(this);
    QFont bold = m_titleLabel->font();
    bold.setBold(true);
    m_titleLabel->setFont(bold);
    m_autoCheck = new AnimatedCheckBox(this);

    m_engineLabel = new QLabel(this);
    m_voiceLabel = new QLabel(this);
    m_speedLabel = new QLabel(this);

    m_engineCombo = new QComboBox(this);
    m_engineCombo->addItem(QString());
    m_voice = new ModelComboBox(this);
    m_voice->setObjectName(QStringLiteral("tts_voice_combo"));
    m_previewBtn = new QPushButton(this);
    auto* voiceRow = new QHBoxLayout;
    voiceRow->addWidget(m_voice, 1);
    voiceRow->addWidget(m_previewBtn);

    m_speed = new QDoubleSpinBox(this);
    m_speed->setRange(0.5, 2.0);
    m_speed->setSingleStep(0.1);
    m_speed->setValue(1.0);

    m_hintLabel = new QLabel(this);
    m_hintLabel->setWordWrap(true);
    UiFont::setStyleSheet(m_hintLabel, QStringLiteral("color: gray; font-size: 8pt;"));
    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);

    m_grid->addWidget(m_titleLabel, 0, 0);
    m_grid->addWidget(m_autoCheck, 0, 1, Qt::AlignLeft | Qt::AlignVCenter);
    m_grid->addWidget(m_engineLabel, 1, 0);
    m_grid->addWidget(m_engineCombo, 1, 1);
    m_grid->addWidget(m_speedLabel, 1, 2);
    m_grid->addWidget(m_speed, 1, 3);
    m_grid->addWidget(m_voiceLabel, 2, 0);
    m_grid->addLayout(voiceRow, 2, 1, 1, 3);
    m_grid->addWidget(m_hintLabel, 3, 0, 1, 4);
    m_grid->addWidget(m_statusLabel, 4, 0, 1, 4);

    fillVoices();
    retranslateUi();
}

void VoiceOutputCard::setServices(QNetworkAccessManager* networkManager, QComboBox* deviceCombo)
{
    m_device = deviceCombo;
    refreshDevices();
    m_engine = new SherpaTtsEngine(this);
    m_installer = new TtsVoiceInstaller(networkManager, this);
    loadSettings();

    m_idleTimer = new QTimer(this);
    m_idleTimer->setSingleShot(true);
    m_idleTimer->setInterval(kModelIdleMs);
    connect(m_idleTimer, &QTimer::timeout, this, [this]() {
        if (m_pendingTags.isEmpty() && !m_sink) m_engine->releaseModel();
        else m_idleTimer->start();
    });
    connect(this, &VoiceOutputCard::activeChanged, this, [this](bool active) {
        if (!active) m_engine->releaseModel();
    });

    connect(m_engine, &SherpaTtsEngine::synthesized, this, &VoiceOutputCard::onSynthesized);
    connect(m_engine, &SherpaTtsEngine::failed, this,
            [this](qint64 tag, const QString& cause) { fail(cause, tag); });
    connect(m_engine, &SherpaTtsEngine::voiceDamaged, this, &VoiceOutputCard::onVoiceDamaged);
    connect(m_engine, &SherpaTtsEngine::voiceWorks, this,
            [this](const QString& modelDir) { markVoice(QDir(modelDir).dirName(), false); });
    connect(m_installer, &TtsVoiceInstaller::progress, this, [this](int percent) {
        m_downloadPercent = percent;
        m_voice->refreshBadges();
        m_statusLabel->setText(percent < 0 ? tr("Extracting...") : tr("Downloading %1%").arg(percent));
    });
    connect(m_installer, &TtsVoiceInstaller::finished, this,
            [this](const QString&, bool ok, const QString& cause) {
                m_downloadPercent = -1;
                // 队列里的下一个在这个信号之后才启动
                QTimer::singleShot(0, this, [this]() { updateVoiceState(); });
                if (!ok) emit errorOccurred(QStringLiteral("音色下载失败"), cause);
            });

    connect(m_voice, &QComboBox::currentIndexChanged, this, [this]() {
        updateVoiceState();
        saveSettings();
    });
    connect(m_speed, &QDoubleSpinBox::valueChanged, this, [this]() { saveSettings(); });
    connect(m_device, &QComboBox::activated, this, [this]() { saveSettings(); });
    connect(m_autoCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (!on) stop();
        saveSettings();
        emit activeChanged(isActive());
    });
    m_voice->setBadgeProvider([this](const QString& id) -> ModelComboBox::Badge {
        using State = ModelComboBox::Badge::State;
        if (id.isEmpty()) return {};
        if (m_installer->isPending(id)) {
            const bool active = m_installer->busyId() == id && m_downloadPercent >= 0;
            return { State::Busy, active ? QStringLiteral("%1%").arg(m_downloadPercent) : QString() };
        }
        return { isVoiceUsable(id) ? State::Installed : State::Missing, {} };
    });
    connect(m_voice, &ModelComboBox::downloadRequested, this, [this](const QString& id) {
        for (const TtsVoice& v : TtsVoices::all()) {
            if (v.id != id) continue;
            m_installer->install(v);
            break;
        }
        updateVoiceState();
    });
    connect(m_previewBtn, &QPushButton::clicked, this, [this]() {
        if (m_previewing) {
            stop();
            return;
        }
        setPreviewing(true);
        speak(TtsVoices::sampleText(m_voiceLanguage));
    });

    auto* devices = new QMediaDevices(this);
    connect(devices, &QMediaDevices::audioOutputsChanged, this, &VoiceOutputCard::refreshDevices);
}

void VoiceOutputCard::loadSettings()
{
    QSettings s(ConfigManager::configFilePath(), QSettings::IniFormat);
    s.beginGroup("tts");
    m_loading = true;
    fillVoices();
    const int voice = m_voice->findData(s.value("voice"));
    if (voice >= 0) m_voice->setCurrentIndex(voice);
    m_speed->setValue(s.value("speed", 1.0).toDouble());
    m_autoCheck->setChecked(s.value("speakTranslations", false).toBool());

    const QString device = s.value("outputDevice").toString();
    if (!device.isEmpty()) {
        // 保存的设备暂时不在（拔掉、驱动异常）也保留选择，不能悄悄改从扬声器出声
        if (m_device->findData(device) < 0) m_device->addItem(device, device);
        m_device->setCurrentIndex(m_device->findData(device));
    }
    updateVoiceState();
    m_loading = false;
}

void VoiceOutputCard::saveSettings() const
{
    if (m_loading) return;
    QSettings s(ConfigManager::configFilePath(), QSettings::IniFormat);
    s.beginGroup("tts");
    s.setValue("voice", m_voice->currentData());
    s.setValue("speed", m_speed->value());
    s.setValue("outputDevice", m_device->currentData());
    s.setValue("speakTranslations", m_autoCheck->isChecked());
}

void VoiceOutputCard::setVoiceLanguage(const QString& code)
{
    // zh-Hans / zh-Hant 共用中文音色
    const QString language = code.section(QLatin1Char('-'), 0, 0);
    if (language == m_voiceLanguage) return;
    m_voiceLanguage = language;
    stop();
    const bool loading = m_loading;
    m_loading = true;   // 跟随目标语言换音色不算用户选择，不覆盖已保存的音色
    fillVoices();
    const QSettings s(ConfigManager::configFilePath(), QSettings::IniFormat);
    const int saved = m_voice->findData(s.value("tts/voice"));
    if (saved >= 0) m_voice->setCurrentIndex(saved);
    m_loading = loading;
}

void VoiceOutputCard::fillVoices()
{
    const QString& language = m_voiceLanguage;
    {
        const QSignalBlocker blocker(m_voice);
        m_voice->clear();
        for (const TtsVoice& v : TtsVoices::all()) {
            if (v.language == language) m_voice->addItem(voiceLabel(v), v.id);
        }
        // 保存的音色不属于这个语言时不能落在没下载的第一项上
        for (int i = 0; i < m_voice->count(); ++i) {
            if (!isVoiceUsable(m_voice->itemData(i).toString())) continue;
            m_voice->setCurrentIndex(i);
            break;
        }
    }
    updateVoiceState();
}

QString VoiceOutputCard::voiceLabel(const TtsVoice& voice) const
{
    QStringList tags{ voice.name };
    switch (voice.gender) {
    case TtsGender::Male:    tags << tr("Male"); break;
    case TtsGender::Female:  tags << tr("Female"); break;
    case TtsGender::Multi:   tags << tr("Multiple speakers"); break;
    case TtsGender::Unknown: break;
    }
    // Piper 的质量档写在包名末尾，medium 是常态不标
    if (voice.id.endsWith(QLatin1String("-high"))) tags << tr("High quality");
    else if (voice.id.endsWith(QLatin1String("low"))) tags << tr("Basic quality");
    return tags.join(QStringLiteral(" · "));
}

int VoiceOutputCard::currentVoiceIndex() const
{
    const QString id = m_voice->currentData().toString();
    const auto& voices = TtsVoices::all();
    for (int i = 0; i < voices.size(); ++i) {
        if (voices.at(i).id == id) return i;
    }
    return -1;
}

void VoiceOutputCard::updateVoiceState()
{
    const bool installed = TtsVoiceInstaller::isInstalled(m_voice->currentData().toString());
    const bool busy = m_installer && m_installer->isBusy();
    m_voice->refreshBadges();
    m_previewBtn->setVisible(installed);
    const bool hasVoice = m_voice->count() > 0;
    if (busy) return;
    if (!hasVoice) m_statusLabel->setText(tr("No voice is available for this language"));
    else if (!installed) m_statusLabel->setText(tr("This voice is not downloaded yet"));
    else if (isVoiceUsable(m_voice->currentData().toString())) m_statusLabel->clear();
    else m_statusLabel->setText(tr("This voice's files are damaged. Click the download icon to download it again"));
}

void VoiceOutputCard::refreshDevices()
{
    const QString current = m_device->currentData().toString();
    const QSignalBlocker blocker(m_device);
    m_device->clear();
    m_device->addItem(tr("System default"), QString());
    for (const QAudioDevice& d : QMediaDevices::audioOutputs())
        m_device->addItem(d.description(), d.description());
    if (!current.isEmpty()) {
        if (m_device->findData(current) < 0) m_device->addItem(current, current);
        m_device->setCurrentIndex(m_device->findData(current));
    }
}

void VoiceOutputCard::setCallDevice(const QString& name)
{
    if (name == m_callDevice) return;
    stop();   // 正在读的内容不能换到另一个设备上继续
    m_callDevice = name;
    emit activeChanged(isActive());
}

bool VoiceOutputCard::isActive() const
{
    return m_autoCheck->isChecked() || !m_callDevice.isEmpty();
}

bool VoiceOutputCard::isVoiceReady() const
{
    return isVoiceUsable(m_voice->currentData().toString());
}

bool VoiceOutputCard::isVoiceUsable(const QString& id) const
{
    return m_installer ? !m_installer->needsDownload(id) : TtsVoiceInstaller::isInstalled(id);
}

void VoiceOutputCard::speakTranslation(quint64 seq, const QString& source, const QString& translation)
{
    if (!isActive()) return;
    if (translation.isEmpty() || translation == source) return;
    speak(translation, qint64(seq));
}

void VoiceOutputCard::speakText(const QString& text, const QString& languageCode)
{
    const QString language = languageCode.section(QLatin1Char('-'), 0, 0);
    QString id;
    if (!language.isEmpty() && language != m_voiceLanguage && SherpaTtsEngine::isSupported()) {
        for (const TtsVoice& v : TtsVoices::all()) {
            if (v.language != language || !TtsVoiceInstaller::isInstalled(v.id)) continue;
            const bool usable = isVoiceUsable(v.id);
            // 只有坏的就还用它：可能已经换回了好文件，仍是坏的也能说清是哪个音色、怎么重新下载
            if (usable || id.isEmpty()) id = v.id;
            if (usable) break;
        }
        if (id.isEmpty()) {
            emit errorOccurred(QStringLiteral("语音输出失败"),
                               QStringLiteral("这个语言还没有已下载的音色，请在“语音设置”页里下载"));
            return;
        }
    }
    speak(text, m_nextManualTag++, id);
}

void VoiceOutputCard::speak(const QString& text, qint64 tag, QString id)
{
    if (!m_engine || text.trimmed().isEmpty()) return;
    if (tag >= 0) {
        m_pendingTags.insert(tag);
        emit voiceStateChanged(quint64(tag), VoiceState::Synthesizing);
    }
    // 先于检查音色：有没有下载、坏没坏都读不了，不能让人白下载一遍
    if (!SherpaTtsEngine::isSupported()) {
        fail(QStringLiteral("这个平台的软件版本不含语音合成，无法朗读"), tag);
        return;
    }
    if (id.isEmpty()) id = m_voice->currentData().toString();
    // 重新下载期间坏文件还在，别拿它再试一次、又提示一遍去下载
    if (m_installer->isPending(id)) {
        fail(QStringLiteral("音色正在下载，下载完再朗读"), tag);
        return;
    }
    // 发现坏了的照样试：用户可能自己换回了好文件
    if (!TtsVoiceInstaller::isInstalled(id)) {
        fail(QStringLiteral("所选音色尚未下载，请在“语音设置”页里下载"), tag);
        return;
    }
    m_idleTimer->start();
    m_engine->synthesize({ TtsVoiceInstaller::voiceDir(id), text.trimmed(), 0, float(m_speed->value()), tag });
}

void VoiceOutputCard::stop()
{
    if (m_engine) m_engine->cancel();
    m_playQueue.clear();
    releaseSink();
    setPreviewing(false);
    for (qint64 tag : std::as_const(m_pendingTags)) emit voiceStateChanged(quint64(tag), VoiceState::None);
    m_pendingTags.clear();
    m_playingTag = -1;
    m_streaming = false;
}

void VoiceOutputCard::setPreviewing(bool on)
{
    m_previewing = on;
    m_previewBtn->setText(on ? tr("Stop") : tr("Try"));
}

void VoiceOutputCard::onSynthesized(qint64 tag, const std::vector<float>& samples, int sampleRate, int)
{
    // 这一句已经被停掉或判失败，它后续的音频不再播
    if (tag >= 0 ? !m_pendingTags.contains(tag) : !m_previewing) return;
    m_playQueue.append({ samples, sampleRate, tag });
    if (!m_sink) playNext();
}

void VoiceOutputCard::playNext()
{
    releaseSink();
    while (!m_playQueue.isEmpty() && m_playQueue.first().samples.empty()) {
        const qint64 finished = m_playQueue.takeFirst().tag;
        m_streaming = false;
        m_playingTag = -1;
        if (finished >= 0) {
            m_pendingTags.remove(finished);
            emit voiceStateChanged(quint64(finished), VoiceState::Done);
        }
    }
    if (m_playQueue.isEmpty()) {
        // 队列空但这句还没合成完时，等下一段音频
        if (!m_streaming) setPreviewing(false);
        return;
    }
    m_streaming = true;

    const QString wanted = m_callDevice.isEmpty() ? m_device->currentData().toString() : m_callDevice;
    QAudioDevice device;
    if (wanted.isEmpty()) {
        device = QMediaDevices::defaultAudioOutput();
    } else {
        for (const QAudioDevice& d : QMediaDevices::audioOutputs()) {
            if (d.description() == wanted) device = d;
        }
    }
    if (device.isNull()) {
        fail(QStringLiteral("找不到输出设备：%1").arg(wanted.isEmpty() ? QStringLiteral("系统默认") : wanted));
        return;
    }

    // 按设备自身格式播放，避免虚拟声卡两端采样率不一致时无声
    const QAudioFormat format = device.preferredFormat();
    const Audio audio = m_playQueue.takeFirst();
    m_playingTag = audio.tag;   // 先记下：下面任何一步失败，都要算到这一句头上
    const QByteArray pcm = toDevicePcm(audio.samples, audio.sampleRate, format);
    if (pcm.isEmpty()) {
        fail(QStringLiteral("输出设备的音频格式不受支持"));
        return;
    }

    m_buffer = new QBuffer(this);
    m_buffer->setData(pcm);
    m_buffer->open(QIODevice::ReadOnly);
    m_sink = new QAudioSink(device, format, this);
    connect(m_sink, &QAudioSink::stateChanged, this, [this, sink = m_sink](QAudio::State state) {
        if (sink != m_sink) return;
        if (state == QAudio::IdleState) playNext();
        else if (state == QAudio::StoppedState && sink->error() != QAudio::NoError)
            fail(QStringLiteral("无法打开输出设备，请检查是否被独占"));
    }, Qt::QueuedConnection);
    if (audio.tag >= 0) emit voiceStateChanged(quint64(audio.tag), VoiceState::Playing);
    m_sink->start(m_buffer);
    if (m_sink->error() != QAudio::NoError) fail(QStringLiteral("无法打开输出设备，请检查是否被独占"));
}

void VoiceOutputCard::releaseSink()
{
    if (!m_sink) return;
    m_sink->disconnect(this);
    m_sink->stop();
    m_sink->deleteLater();
    m_sink = nullptr;
    m_buffer->deleteLater();
    m_buffer = nullptr;
}

void VoiceOutputCard::fail(const QString& cause, qint64 tag)
{
    LOG_WARN(QStringLiteral("Voice output failed, playback queue cleared: %1").arg(cause));
    // 只标被丢掉的句子；还在合成队列里的稍后照常播放
    QSet<qint64> dropped{ tag, m_playingTag };
    for (const Audio& a : std::as_const(m_playQueue)) dropped.insert(a.tag);
    m_playQueue.clear();
    releaseSink();
    setPreviewing(false);
    m_streaming = false;
    for (qint64 t : std::as_const(dropped)) {
        if (t < 0) continue;
        m_pendingTags.remove(t);
        emit voiceStateChanged(quint64(t), VoiceState::Failed);
    }
    m_playingTag = -1;
    emit errorOccurred(QStringLiteral("语音输出失败"), cause);
}

void VoiceOutputCard::markVoice(const QString& id, bool damaged)
{
    if (m_installer->setDamaged(id, damaged)) updateVoiceState();
}

void VoiceOutputCard::onVoiceDamaged(qint64 tag, const QString& modelDir)
{
    const QString id = QDir(modelDir).dirName();
    markVoice(id, true);
    // 这一句已经被停掉：标上就行，不打断后来在播的
    if (tag >= 0 ? !m_pendingTags.contains(tag) : !m_previewing) return;
    for (const TtsVoice& v : TtsVoices::all()) {
        if (v.id != id) continue;
        // 不在下拉框里的，得先换目标语言才看得到；中文在目标语言里分简繁，没有“中文”这一项
        const QString language = m_voice->findData(id) >= 0 ? QString()
            : v.language == QLatin1String("zh") ? QCoreApplication::translate("MainWin", "Simplified Chinese")
                                                : LanguageCatalog::displayName(LanguageCatalog::keyOfCode(v.language));
        fail(TtsVoices::damagedCause(v, language), tag);
        break;
    }
}

void VoiceOutputCard::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange) retranslateUi();
    QFrame::changeEvent(event);
}

void VoiceOutputCard::retranslateUi()
{
    m_titleLabel->setText(tr("Voice output"));
    m_engineLabel->setText(tr("Speech engine"));
    m_engineCombo->setItemText(0, tr("Local (offline)"));
    m_voiceLabel->setText(tr("Voice"));
    m_speedLabel->setText(tr("Speed"));
    m_hintLabel->setText(tr("To let the other side of a call hear it, choose Headphones + CABLE "
                            "under Audio Preset in basic settings."));
    m_autoCheck->setToolTip(tr("Read translated dictation aloud. Requires translation to be on. "
                               "With speakers, the microphone may pick the speech up again."));
    m_previewBtn->setText(m_previewing ? tr("Stop") : tr("Try"));
    if (m_device && m_device->count() > 0) m_device->setItemText(0, tr("System default"));
    for (const TtsVoice& v : TtsVoices::all()) {
        const int i = m_voice->findData(v.id);
        if (i >= 0) m_voice->setItemText(i, voiceLabel(v));
    }
    if (m_installer && !m_installer->isBusy()) updateVoiceState();
}
