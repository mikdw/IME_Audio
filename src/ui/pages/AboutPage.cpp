#include "AboutPage.h"
#include "ui/controls/UiFont.h"
#include "app/version.h"
#include "services/UpdateManager.h"
#include "sherpa/ModelLicenses.h"
#include "sherpa/SherpaConfig.h"
#include "ui/models/UpdateStatusModel.h"
#include "utils/AppPaths.h"
#include "utils/CrashHistory.h"
#include <QApplication>
#include <QDesktopServices>
#include <QEvent>
#include <QFile>
#include <QMap>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextEdit>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

AboutPage::AboutPage(QWidget* parent)
    : QWidget(parent), m_status(std::make_unique<UpdateStatusModel>())
{
    setupUi();
}

AboutPage::~AboutPage() = default;

bool AboutPage::isUserDriven() const
{
    return m_status->isUserDriven();
}

QString AboutPage::loadChangelog() const
{
    QFile file(":/CHANGELOG.md");
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) return QString::fromUtf8(file.readAll());
    return tr("暂无更新说明。");
}

QString AboutPage::buildLicenseHtml() const
{
    using Commercial = ModelLicenses::Commercial;
    struct Row { QString name; QString repoId; ModelLicenses::Entry entry; };
    QList<Row> groups[3];   // 按 Commercial 枚举值：Yes / No / Unverified

    // 同一模型会出现在多个语言分组里，按仓库 ID 去重；实时字幕的流式伴随模型不在语言表里，要单独并入。
    // GPU 变体与 CPU 行是同一份权重的不同精度，只列 CPU 行
    // GetModelsByLanguage 返回的是显示名，不是仓库 ID，这里要用 ModelEntry 的 repoPath
    QMap<QString, QString> models;   // repoId -> displayName，同一模型在多个语言里只记一次
    for (const QString& language : ModelRegistry::GetLanguages()) {
        for (const ModelEntry& entry : ModelRegistry::GetModelEntriesByLanguage(language)) {
            if (!ModelRegistry::IsGpuVariant(entry.repoPath)) models.insert(entry.repoPath, entry.displayName);
        }
        const QString streaming = ModelRegistry::StreamingModelFor(language);
        if (const ModelDescriptor* desc = ModelRegistry::Find(streaming); desc && !models.contains(streaming))
            models.insert(streaming, desc->displayName);
    }
    for (auto it = models.cbegin(); it != models.cend(); ++it) {
        const ModelLicenses::Entry e = ModelLicenses::find(it.key());
        groups[static_cast<int>(e.commercial)].append({ it.value(), it.key(), e });
    }

    auto attribution = [this](const QString& kind) {
        if (kind == QLatin1String("notice")) return tr("Keep the copyright and license notice");
        if (kind == QLatin1String("credit")) return tr("Credit the original authors and state the license");
        if (kind == QLatin1String("indic"))
            return tr("Show \"Built with Indic-Transcribe from Bodhan AI / AI4Bharat\"; derivatives keep the same license; hosting for third parties needs written approval");
        if (kind == QLatin1String("nvidia")) return tr("Ship the license text that comes with the model repository");
        if (kind == QLatin1String("restricted")) return tr("No open license; do not redistribute or use commercially without the owner's permission");
        if (kind == QLatin1String("sharealike")) return tr("Credit the authors; derivatives must use the same license (CC-BY-SA)");
        if (kind == QLatin1String("funasr")) return tr("Credit the source and authors and keep the model name (FunASR Model License)");
        return QString();
    };

    const struct { Commercial kind; QString title; } sections[] = {
        { Commercial::Yes, tr("Commercial use allowed") },
        { Commercial::No, tr("Non-commercial use only") },
        { Commercial::Unverified, tr("Not verified") },
    };

    QString html = QStringLiteral("<p>") + tr("Licenses are taken from each model repository's own declaration; this is not legal advice. "
                                              "Models not listed in the license table are shown as not verified, never as allowed.").toHtmlEscaped()
                   + QStringLiteral("</p>");
    for (const auto& s : sections) {
        QList<Row> rows = groups[static_cast<int>(s.kind)];
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.name.localeAwareCompare(b.name) < 0; });
        html += QStringLiteral("<h3>%1 (%2)</h3>").arg(s.title.toHtmlEscaped()).arg(rows.size());
        if (rows.isEmpty()) {
            html += QStringLiteral("<p>-</p>");
            continue;
        }
        html += QStringLiteral("<table cellspacing=\"0\" cellpadding=\"4\" width=\"100%\">");
        for (const Row& r : rows) {
            html += QStringLiteral("<tr><td>%1<br><small>%2</small></td>").arg(r.name.toHtmlEscaped(), r.repoId.toHtmlEscaped());
            if (s.kind == Commercial::Unverified) {
                html += QStringLiteral("<td></td><td></td></tr>");
            } else {
                html += QStringLiteral("<td>%1</td><td>%2</td></tr>")
                            .arg(r.entry.license.toHtmlEscaped(), attribution(r.entry.attribution).toHtmlEscaped());
            }
        }
        html += QStringLiteral("</table>");
    }
    return html;
}

void AboutPage::setupUi()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(16);

    auto* header = new QHBoxLayout;
    header->setSpacing(20);
    m_iconLabel = new QLabel(this);
    const QPixmap icon(":/title_icon");
    if (!icon.isNull()) m_iconLabel->setPixmap(icon.scaled(96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    m_iconLabel->setFixedSize(96, 96);
    header->addWidget(m_iconLabel, 0, Qt::AlignTop);

    auto* titleCol = new QVBoxLayout;
    titleCol->setSpacing(4);
    m_titleLabel = new QLabel(QApplication::applicationName().isEmpty() ? QStringLiteral("ImeAudio")
                                                                        : QApplication::applicationName(), this);
    UiFont::setStyleSheet(m_titleLabel, QStringLiteral("font-size: 22pt; font-weight: bold;"));   // 应用样式表会盖掉 setFont
    m_versionLabel = new QLabel(this);
    m_versionLabel->setStyleSheet("color: gray;");
    m_descriptionLabel = new QLabel(this);
    m_descriptionLabel->setWordWrap(true);
    titleCol->addWidget(m_titleLabel);
    titleCol->addWidget(m_versionLabel);
    titleCol->addSpacing(6);
    titleCol->addWidget(m_descriptionLabel);
    titleCol->addStretch();
    header->addLayout(titleCol, 1);
    layout->addLayout(header);

    auto* card = new QFrame(this);
    card->setObjectName("aboutCard");
    card->setStyleSheet("QFrame#aboutCard { background: palette(base); border: 1px solid palette(midlight); border-radius: 10px; }");
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(16, 14, 16, 14);
    cardLayout->setSpacing(10);
    m_statusLabel = new QLabel(card);
    m_statusLabel->setWordWrap(true);
    m_progress = new QProgressBar(card);
    m_progress->setRange(0, 100);
    m_progress->setTextVisible(true);
    m_checkBtn = new QPushButton(card);
    m_installBtn = new QPushButton(card);
    m_crashBtn = new QPushButton(card);
    m_aboutQtBtn = new QPushButton(card);
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(10);
    buttons->addWidget(m_checkBtn);
    buttons->addWidget(m_installBtn);
    buttons->addStretch();
    buttons->addWidget(m_crashBtn);
    buttons->addWidget(m_aboutQtBtn);
    cardLayout->addWidget(m_statusLabel);
    cardLayout->addWidget(m_progress);
    cardLayout->addLayout(buttons);
    layout->addWidget(card);

    m_tabs = new QTabWidget(this);
    m_creditsText = new QTextBrowser(this);
    m_creditsText->setOpenExternalLinks(true);
    m_licensesText = new QTextBrowser(this);
    m_licensesText->setOpenExternalLinks(true);
    m_changelogText = new QTextEdit(this);
    m_changelogText->setReadOnly(true);
    m_changelogText->setMarkdown(loadChangelog());
    m_tabs->addTab(m_creditsText, QString());
    m_tabs->addTab(m_licensesText, QString());
    m_tabs->addTab(m_changelogText, QString());
    layout->addWidget(m_tabs, 1);

    connect(m_checkBtn, &QPushButton::clicked, this, [this]() {
        if (!m_updates) return;
        m_status->startCheck();
        refresh();
        m_updates->checkForUpdates();
    });
    connect(m_installBtn, &QPushButton::clicked, this, [this]() {
        if (!m_updates) return;
        m_status->startDownload();
        refresh();
        m_updates->downloadUpdate(UpdateManager::defaultDownloadPath());
    });
    connect(m_aboutQtBtn, &QPushButton::clicked, this, []() { QMessageBox::aboutQt(nullptr, "About Qt"); });

    connect(m_crashBtn, &QPushButton::clicked, this, []() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(CrashHistory(AppPaths::dataDir()).dir()));
    });

    refreshCrashRecords();
    retranslateUi();
}

void AboutPage::refreshCrashRecords()
{
    m_crashBtn->setVisible(CrashHistory(AppPaths::dataDir()).hasRecords());
}

void AboutPage::setUpdateManager(UpdateManager* updates)
{
    m_updates = updates;
    connect(updates, &UpdateManager::updateAvailable, this,
            [this](const QString& version, const QString&, const QString&) { m_status->available(version); refresh(); });
    connect(updates, &UpdateManager::upToDate, this, [this](const QString& v) { m_status->upToDate(v); refresh(); });
    connect(updates, &UpdateManager::updateError, this, [this](const QString& message) { m_status->failed(message); refresh(); });
    connect(updates, &UpdateManager::downloadProgress, this, [this](qint64 r, qint64 t) { m_status->progress(r, t); refresh(); });
    connect(updates, &UpdateManager::downloadFinished, this, [this]() { m_status->downloadFinished(); refresh(); });
}

void AboutPage::refresh()
{
    const UpdateStatusModel::View v = m_status->view();
    m_statusLabel->setText(v.text);
    m_statusLabel->setVisible(!v.text.isEmpty());
    m_checkBtn->setEnabled(v.checkEnabled);
    m_installBtn->setVisible(v.installVisible);
    m_progress->setVisible(v.progressVisible);
    if (v.progressVisible) {
        if (v.percent < 0) m_progress->setRange(0, 0);
        else { m_progress->setRange(0, 100); m_progress->setValue(v.percent); }
    }
}

void AboutPage::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange || event->type() == QEvent::ApplicationPaletteChange) retranslateUi();
    QWidget::changeEvent(event);
}

void AboutPage::retranslateUi()
{
    m_versionLabel->setText(tr("Version %1").arg(QString::fromLatin1(PROJECT_VERSION)));
    m_checkBtn->setText(tr("Check for Updates"));
    m_installBtn->setText(tr("Download and Install"));
    m_aboutQtBtn->setText(tr("About Qt"));
    m_crashBtn->setText(tr("Crash Records"));
    m_crashBtn->setToolTip(tr("Kept on this computer only, never uploaded"));
    // 模型里的文字在状态变化时才生成；换语言后重新取一遍
    refresh();

    m_descriptionLabel->setText(
        tr("ImeAudio 是一款专注于输入法语音辅助的桌面工具，"
           "支持音频采集、语音转换与快捷键控制，帮助你更高效地完成日常输入操作。"));

    // Kroko 社区模型为 CC-BY-SA 许可，要求注明来源
    const QStringList credits = {
        tr("语音识别基于 sherpa-onnx（k2-fsa，Apache-2.0）。"
           "英、法、德、西语实时字幕使用 Kroko ASR 社区模型（Banafo，https://kroko.ai，CC-BY-SA 许可）。"),
        tr("本地离线翻译使用 Firefox Translations 的 Bergamot 模型（Mozilla，MPL-2.0，https://github.com/mozilla/firefox-translations-models）。"),
        tr("尼泊尔语识别使用 Indic-Transcribe 模型（Indic Open Model License）。"
           "Built with Indic-Transcribe from Bodhan AI / AI4Bharat。"),
        tr("海地克里奥尔语识别提供三个社区微调的 Whisper 模型，由本软件转换为 sherpa-onnx 格式："
           "misterkissi/whisper-small-haitian-creole（CC-BY-NC-SA-4.0，仅限非商用）、"
           "phatjmo/whisper-medium-hat 和 ZeeshanGeoPk/haitian-speech-to-text（Apache-2.0）。"
           "三者都用 CMU 海地克里奥尔语语料训练，与评测集同源，准确度评分偏高；"
           "在与之无关的口语录音上，Omnilingual 1B 更准。"),
    };
    static const QRegularExpression url(QStringLiteral("(https?://[A-Za-z0-9./_-]+)"));
    QString html;
    for (const QString& c : credits) {
        QString p = c.toHtmlEscaped();
        p.replace(url, QStringLiteral("<a href=\"\\1\">\\1</a>"));
        html += QStringLiteral("<p>") + p + QStringLiteral("</p>");
    }
    m_creditsText->document()->setDefaultStyleSheet(QStringLiteral("a { color: %1; }").arg(palette().color(QPalette::Link).name()));
    m_creditsText->setHtml(html);
    m_licensesText->setHtml(buildLicenseHtml());
    m_tabs->setTabText(0, tr("开源组件与许可"));
    m_tabs->setTabText(1, tr("Model Licenses"));
    m_tabs->setTabText(2, tr("更新说明"));
}
