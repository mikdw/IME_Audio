#include "FileTranscribeWidget.h"
#include "ui/controls/UiFont.h"
#include "ui/delegates/FileTaskDelegate.h"
#include "ui/controls/AnimatedCheckbox.h"
#include "ui/controls/LinkInputDialog.h"
#include <QNetworkAccessManager>
#include <QPointer>
#include <QStandardPaths>
#include <QLabel>
#include <QListView>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextCursor>
#include <QSplitter>
#include <QFrame>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFileDialog>
#include <QFileInfo>
#include <QFile>
#include <QDir>
#include <QDirIterator>
#include <QLocale>
#include <QUrl>
#include <QMenu>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QClipboard>
#include <QGuiApplication>
#include <QDesktopServices>
#include <QTimer>
#include "config/AppConfig.h"
#include "services/TranscriptionService.h"
#include "sherpa/LanguageCatalog.h"
#include "sherpa/ModelLoadCheck.h"
#include "services/interfaces/local_recognizer.h"
#include "services/FileAudioFactory.h"
#include "sherpa/SherpaConfig.h"
#include "utils/AppPaths.h"
#include "utils/Logger.h"

namespace {

qint64 directorySize(const QString& path)
{
    qint64 total = 0;
    QDirIterator it(path, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        total += it.fileInfo().size();
    }
    return total;
}

void setPreviewText(QPlainTextEdit* edit, const QString& text, bool sameFile)
{
    const QString shown = edit->toPlainText();
    if (shown == text) return;

    QScrollBar* bar = edit->verticalScrollBar();
    const bool atBottom = bar->value() >= bar->maximum() - 4;
    if (sameFile && !shown.isEmpty() && text.startsWith(shown)) {
        // 转录结果按提交顺序追加，用户的滚动位置和选区都原样保留
        QTextCursor cursor(edit->document());
        cursor.movePosition(QTextCursor::End);
        cursor.insertText(text.mid(shown.size()));
        if (atBottom) bar->setValue(bar->maximum());
    } else {
        // 换文件、失败、重试等内容整体变化时才整篇替换。回到顶部
        const int pos = bar->value();
        edit->setPlainText(text);
        if (sameFile) bar->setValue(atBottom ? bar->maximum() : pos);
    }
}

ModelLoadCheck::Notice notInstalledNotice(const SherpaConfig& settings)
{
    LOG_WARN(QString("Selected recognition model is not installed (languageModel=%1, localModelRepoId=%2)")
                 .arg(settings.languageModel, settings.localModelRepoId));
    return ModelLoadCheck::notInstalledNotice(LanguageCatalog::displayName(settings.languageModel),
                                              settings.localModelRepoId);
}
}

FileTranscribeWidget::FileTranscribeWidget(QWidget* parent) : QWidget(parent)
{
    setAcceptDrops(true);
    setupUi();
}

void FileTranscribeWidget::setServices(QNetworkAccessManager* networkManager,
                                       TranscriptionService* transcription,
                                       LocalRecognizer* sherpa,
                                       const AppConfig* config)
{
    m_transcription = transcription;
    m_sherpa = sherpa;
    m_config = config;
    m_pipeline = new FileTranscriptionPipeline(networkManager, transcription, sherpa, createFileAudio(this), this);
    if (!m_pipeline->canSeparate()) m_separateCheck->setEnabled(false);
    retranslateUi();   // 能不能分离人声现在才知道，提示文字跟着变
    connect(sherpa, &LocalRecognizer::loadProviderResolved, this,
            [this](const GpuLoadResult& result) { m_run.loadFinished(result.success); });
    connect(m_pipeline, &FileTranscriptionPipeline::downloadToolStatus, this, [this](const QString& text) {
        m_statusLabel->setText(text.isEmpty() ? tr("Downloading audio...") : text);
    });
    connect(m_pipeline, &FileTranscriptionPipeline::downloadTitle, this, [this](quint64 id, const QString& title) {
        const int row = m_model->rowOfLink(id);
        if (row >= 0) m_model->setTitle(row, title);
    });
    connect(m_pipeline, &FileTranscriptionPipeline::downloadFinished,
            this, &FileTranscribeWidget::onLinkFinished);
    connect(m_pipeline, &FileTranscriptionPipeline::downloadProgress, this, [this](quint64 id, int percent) {
        const int row = m_model->rowOfLink(id);
        if (row >= 0) m_model->setDownloadPercent(row, percent);
    });
    connect(m_pipeline, &FileTranscriptionPipeline::stateChanged,
            this, &FileTranscribeWidget::onPipelineStateChanged);
    connect(m_pipeline, &FileTranscriptionPipeline::segmentReady,
            this, &FileTranscribeWidget::onPipelineSegmentReady);
    connect(m_pipeline, &FileTranscriptionPipeline::translationReady,
            this, &FileTranscribeWidget::onPipelineTranslationReady);
    connect(m_pipeline, &FileTranscriptionPipeline::translationFailed,
            this, &FileTranscribeWidget::onTranslationFailed);
    connect(m_pipeline, &FileTranscriptionPipeline::vocalsReady, this, [this](int row, const QString& path) {
        if (row < 0 || row >= m_model->rowCount()) {
            QFile::remove(path);
            return;
        }
        discardVocals(row);
        m_model->setVocalsPath(row, path);
    });
    connect(m_pipeline, &FileTranscriptionPipeline::fileFinished,
            this, &FileTranscribeWidget::onPipelineFileFinished);
}

void FileTranscribeWidget::setupUi()
{
    m_model = new FileTaskModel(this);

    m_addBtn = new QPushButton(this);
    m_addLinkBtn = new QPushButton(this);
    m_clearCacheBtn = new QPushButton(this);
    m_transcribeBtn = new QPushButton(this);
    m_exportBtn = new QPushButton(this);
    m_exportTxtCheck = new AnimatedCheckBox(this);
    m_exportTxtCheck->setChecked(true);
    m_exportSrtCheck = new AnimatedCheckBox(this);
    m_separateCheck = new AnimatedCheckBox(this);
    m_exportTranslationCheck = new AnimatedCheckBox(this);
    m_exportTranslationCheck->setChecked(true);
    m_timestampCheck = new AnimatedCheckBox(this);
    m_timestampCheck->setChecked(true);
    connect(m_timestampCheck, &QCheckBox::toggled, this, [this]() { updatePreview(); });

    auto* toolbar = new QHBoxLayout;
    toolbar->addWidget(m_addBtn);
    toolbar->addWidget(m_addLinkBtn);
    toolbar->addWidget(m_transcribeBtn);
    toolbar->addWidget(m_separateCheck);
    toolbar->addStretch();
    toolbar->addWidget(m_clearCacheBtn);

    m_hintLabel = new QLabel(this);
    m_hintLabel->setAlignment(Qt::AlignCenter);
    m_hintLabel->setWordWrap(true);
    // 底色也画成圆角的，否则外层容器的直角底色会露出来
    m_hintLabel->setStyleSheet(QStringLiteral(
        "QLabel { border: 2px dashed rgba(255, 255, 255, 60); border-radius: 10px; background-color: rgba(255, 255, 255, 8); }"));

    m_list = new QListView(this);
    m_list->setModel(m_model);
    m_list->setItemDelegate(new FileTaskDelegate(m_list));
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setUniformItemSizes(true);
    // 必须用 IconMode：ListMode 会把条目拉伸成整行宽度，不会平铺
    m_list->setViewMode(QListView::IconMode);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setSpacing(0);
    m_list->setMovement(QListView::Static);
    // IconMode 会让列表自己接收拖放并吞掉文件，关掉后拖放才会交给本控件的 dropEvent
    m_list->setDragDropMode(QAbstractItemView::NoDragDrop);
    m_list->setAcceptDrops(false);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setMouseTracking(true);
    m_list->setObjectName("file_task_list");
    m_list->setStyleSheet(QStringLiteral("QListView#file_task_list { background: transparent; border: none; }"));
    m_list->viewport()->setAutoFillBackground(false);

    m_listStack = new QStackedWidget(this);
    // 容器透明，圆角只由提示区自己画，避免直角的页面底色盖住圆角
    m_listStack->setObjectName("file_list_stack");
    m_listStack->setStyleSheet(QStringLiteral("QStackedWidget#file_list_stack { background: transparent; }"));
    m_listStack->addWidget(m_hintLabel);
    m_listStack->addWidget(m_list);

    m_previewTitle = new QLabel(this);
    m_copyBtn = new QPushButton(this);
    m_preview = new QPlainTextEdit(this);
    m_preview->setReadOnly(true);
    m_preview->setObjectName("preview_text");
    m_preview->setStyleSheet(QStringLiteral(
        "QPlainTextEdit#preview_text { border: none; border-radius: 8px; background-color: rgba(0, 0, 0, 40); padding: 8px; }"));

    m_copyTranslationBtn = new QPushButton(this);
    m_translationPreview = new QPlainTextEdit(this);
    m_translationPreview->setReadOnly(true);
    m_translationPreview->setObjectName("translation_preview_text");
    m_translationPreview->setStyleSheet(QStringLiteral(
        "QPlainTextEdit#translation_preview_text { border: none; border-radius: 8px; background-color: rgba(0, 0, 0, 40); padding: 8px; }"));
    m_translationPreview->hide();

    QFont titleFont = m_previewTitle->font();
    titleFont.setBold(true);
    m_previewTitle->setFont(titleFont);

    auto* previewHeader = new QHBoxLayout;
    previewHeader->addWidget(m_previewTitle, 1);
    previewHeader->addWidget(m_timestampCheck);
    previewHeader->addWidget(m_exportTxtCheck);
    previewHeader->addWidget(m_exportSrtCheck);
    previewHeader->addWidget(m_exportTranslationCheck);
    previewHeader->addWidget(m_exportBtn);
    previewHeader->addWidget(m_copyBtn);
    previewHeader->addWidget(m_copyTranslationBtn);

    auto* textSplitter = new QSplitter(Qt::Horizontal, this);
    textSplitter->setHandleWidth(10);
    textSplitter->setStyleSheet(QStringLiteral("QSplitter::handle { background: transparent; }"));
    textSplitter->addWidget(m_preview);
    textSplitter->addWidget(m_translationPreview);
    textSplitter->setChildrenCollapsible(false);
    textSplitter->setStretchFactor(0, 1);
    textSplitter->setStretchFactor(1, 1);

    auto* previewPanel = new QWidget(this);
    // 底色透明，否则页面底色会在卡片里露出一条比卡片亮的横带（标题行尤其明显）
    previewPanel->setObjectName("preview_panel");
    previewPanel->setStyleSheet(QStringLiteral("QWidget#preview_panel { background: transparent; }"));
    auto* previewLayout = new QVBoxLayout(previewPanel);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    previewLayout->setSpacing(8);
    previewLayout->addLayout(previewHeader);
    previewLayout->addWidget(textSplitter, 1);

    // 不再限制预览区和列表区的最大高度：高度由窗口和中间的分隔条决定，
    const auto fitMinimumHeights = [this]() {
        const int tileHeight = m_list->itemDelegate()->sizeHint(QStyleOptionViewItem(), QModelIndex()).height();
        m_listStack->setMinimumHeight(tileHeight);
        m_preview->ensurePolished();
        m_preview->setMinimumHeight(m_preview->fontMetrics().lineSpacing() * 4);
        m_translationPreview->setMinimumHeight(m_preview->minimumHeight());
    };
    fitMinimumHeights();
    connect(UiFont::notifier(), &UiFont::Notifier::changed, this, [this, fitMinimumHeights]() {
        fitMinimumHeights();
        m_list->doItemsLayout();
    });

    auto* topCard = new QFrame(this);
    topCard->setProperty("card", true);
    auto* topLayout = new QVBoxLayout(topCard);
    topLayout->setContentsMargins(14, 12, 14, 12);
    topLayout->setSpacing(10);
    topLayout->addLayout(toolbar);
    topLayout->addWidget(m_listStack, 1);

    auto* previewCard = new QFrame(this);
    previewCard->setProperty("card", true);
    auto* previewCardLayout = new QVBoxLayout(previewCard);
    previewCardLayout->setContentsMargins(14, 12, 14, 12);
    previewCardLayout->addWidget(previewPanel);

    auto* splitter = new QSplitter(Qt::Vertical, this);
    splitter->setHandleWidth(10);
    // 分隔条用透明底，露出页面底色；默认的深色条会被看成一条黑线
    splitter->setStyleSheet(QStringLiteral("QSplitter::handle { background: transparent; }"));
    splitter->addWidget(topCard);
    splitter->addWidget(previewCard);
    splitter->setChildrenCollapsible(false);
    splitter->setStretchFactor(0, 0);   // 列表区保持自己的建议高度，多出来的空间全给转录预览
    splitter->setStretchFactor(1, 1);

    m_statusLabel = new QLabel(this);
    m_openFolderBtn = new QPushButton(this);
    m_openFolderBtn->hide();

    auto* statusRow = new QHBoxLayout;
    statusRow->addWidget(m_statusLabel, 1);
    statusRow->addWidget(m_openFolderBtn);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->addWidget(splitter, 1);
    layout->addLayout(statusRow);

    m_animTimer = new QTimer(this);
    m_animTimer->setInterval(80);
    connect(m_animTimer, &QTimer::timeout, this, [this]() {
        const bool decoding = m_currentRow >= 0 && m_currentRow < m_model->rowCount()
                              && m_model->task(m_currentRow).state == FileTask::State::Decoding;
        if (decoding || m_model->count(FileTask::State::Downloading) > 0)
            m_list->viewport()->update();
    });

    connect(m_addBtn, &QPushButton::clicked, this, &FileTranscribeWidget::chooseFiles);
    connect(m_addLinkBtn, &QPushButton::clicked, this, &FileTranscribeWidget::addLinksClicked);
    connect(m_clearCacheBtn, &QPushButton::clicked, this, &FileTranscribeWidget::clearCache);
    connect(m_transcribeBtn, &QPushButton::clicked, this, [this]() {
        if (m_busy) cancel();
        else transcribeClicked();
    });
    connect(m_exportBtn, &QPushButton::clicked, this, &FileTranscribeWidget::exportResults);
    connect(m_exportTxtCheck, &AnimatedCheckBox::toggled, this, [this]() { updateButtons(); });
    connect(m_exportSrtCheck, &AnimatedCheckBox::toggled, this, [this]() { updateButtons(); });
    connect(m_copyBtn, &QPushButton::clicked, this, &FileTranscribeWidget::copyPreview);
    connect(m_copyTranslationBtn, &QPushButton::clicked, this, &FileTranscribeWidget::copyTranslation);
    connect(m_openFolderBtn, &QPushButton::clicked, this, [this]() {
        if (!m_lastExportDir.isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(m_lastExportDir));
    });
    connect(m_list, &QListView::customContextMenuRequested, this, &FileTranscribeWidget::showContextMenu);
    connect(m_list->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() { updateButtons(); });
    connect(m_list->selectionModel(), &QItemSelectionModel::currentChanged, this, [this]() { updatePreview(); });

    connect(m_model, &QAbstractItemModel::dataChanged, this, [this](const QModelIndex& top, const QModelIndex& bottom) {
        const int cur = m_list->currentIndex().row();
        if (cur >= top.row() && cur <= bottom.row()) updatePreview();
        updateButtons();
        updateAnimTimer();
    });
    auto onStructureChanged = [this]() {
        m_listStack->setCurrentIndex(m_model->rowCount() > 0 ? 1 : 0);
        updatePreview();
        updateButtons();
        updateAnimTimer();
    };
    connect(m_model, &QAbstractItemModel::rowsInserted, this, onStructureChanged);
    connect(m_model, &QAbstractItemModel::rowsRemoved, this, onStructureChanged);
    connect(m_model, &QAbstractItemModel::modelReset, this, onStructureChanged);

    retranslateUi();
    updateButtons();
}

void FileTranscribeWidget::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange) {
        this->retranslateUi();
    }
    QWidget::changeEvent(event);
}

void FileTranscribeWidget::showEvent(QShowEvent* event)
{
    m_translationActive = m_transcription && m_transcription->fileTranslationActive();
    updatePreview();
    QWidget::showEvent(event);
}

void FileTranscribeWidget::retranslateUi()
{
    m_addBtn->setText(tr("Add Files"));
    m_addLinkBtn->setText(tr("Add Links"));
    m_addLinkBtn->setToolTip(tr("Download the audio of public Facebook or YouTube links and transcribe it"));
    m_clearCacheBtn->setText(tr("Clear Cache"));
    m_clearCacheBtn->setToolTip(tr("Delete the audio downloaded from links and the temporary separated vocals. "
                                   "Finished transcriptions stay; links are downloaded again if you re-transcribe them"));
    m_timestampCheck->setLabelText(tr("Timestamps"));
    m_timestampCheck->setToolTip(tr("Show the time of each line and include it when copying or exporting TXT"));
    m_exportTxtCheck->setLabelText(tr("TXT"));
    m_exportSrtCheck->setLabelText(tr("SRT subtitles"));
    m_exportSrtCheck->setToolTip(tr("Timestamps follow speech pauses, one subtitle per detected sentence"));
    m_separateCheck->setLabelText(tr("Separate vocals"));
    m_separateCheck->setToolTip(!m_pipeline || m_pipeline->canSeparate()
        ? tr("Remove music and background sound before transcribing. Downloads a 67 MB model on first use; slower on long files")
        : tr("Vocal separation is not available on this platform"));
    m_hintLabel->setText(tr("Drop audio files here, or click \"Add Files\" / \"Add Links\""));
    m_copyBtn->setText(tr("Copy"));
    m_preview->setPlaceholderText(tr("Select a file to view its transcription"));
    m_exportTranslationCheck->setLabelText(tr("Translation"));
    m_exportTranslationCheck->setToolTip(tr("Also export the translation as name.<language>.txt / .srt"));
    m_copyTranslationBtn->setText(tr("Copy Translation"));
    m_translationPreview->setPlaceholderText(tr("The translation appears here as each segment finishes"));
    m_openFolderBtn->setText(tr("Open Folder"));

    // 预览标题未选中时是"Transcription"；卡片状态文字由模型在绘制时 tr，重绘即可刷新
    updatePreview();
    updateButtons();
    m_list->viewport()->update();
}

void FileTranscribeWidget::dragEnterEvent(QDragEnterEvent* event)
{
    LOG_INFO(QString("[DIAG-DND] dragEnter formats=%1 hasUrls=%2 action=%3")
                 .arg(event->mimeData()->formats().join(','))
                 .arg(event->mimeData()->hasUrls()).arg(int(event->proposedAction())));
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void FileTranscribeWidget::dropEvent(QDropEvent* event)
{
    QStringList paths;
    for (const QUrl& url : event->mimeData()->urls()) {
        LOG_INFO(QString("[DIAG-DND] drop url=%1 local=%2").arg(url.toString()).arg(url.isLocalFile()));
        if (url.isLocalFile()) paths << url.toLocalFile();
    }
    addFiles(paths);
}

void FileTranscribeWidget::chooseFiles()
{
    addFiles(QFileDialog::getOpenFileNames(
        this, tr("Choose Audio Files"), QString(),
        tr("Audio Files (*.wav *.mp3 *.m4a *.aac *.flac *.ogg *.opus *.wma *.mp4 *.mkv);;All Files (*)")));
}

void FileTranscribeWidget::updateAnimTimer()
{
    // 解码中和下载中的"未知进度"条都靠这个定时器重绘
    if (m_busy || m_model->count(FileTask::State::Downloading) > 0) {
        if (!m_animTimer->isActive()) m_animTimer->start();
    } else {
        m_animTimer->stop();
    }
}

void FileTranscribeWidget::addLinksClicked()
{
    if (!FileTranscriptionPipeline::isDownloadSupported()) {
        emit errorOccurred(QStringLiteral("暂不支持链接下载"), QStringLiteral("当前系统没有可用的下载组件"));
        return;
    }
    LinkInputDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) return;
    startDownloads(dialog.links());
    if (!dialog.invalidLines().isEmpty())
        m_statusLabel->setText(tr("%1 invalid lines ignored").arg(dialog.invalidLines().size()));
}

void FileTranscribeWidget::startDownloads(const QStringList& urls)
{
    if (urls.isEmpty() || !m_pipeline) return;
    int added = 0;
    for (const QString& url : urls) {
        const int row = m_model->addLink(url);
        if (row < 0) continue;
        enqueueDownload(row);
        ++added;
    }
    m_statusLabel->setText(added > 0 ? tr("Added %1 links").arg(added) : tr("No new links added"));
}

void FileTranscribeWidget::enqueueDownload(int row)
{
    if (!m_pipeline) return;
    const quint64 id = m_pipeline->enqueueDownload(m_model->task(row).url);
    m_model->setLinkId(row, id);
}

void FileTranscribeWidget::onLinkFinished(quint64 id, bool ok, const QString& path, const QString& title, const QString& error)
{
    const int row = m_model->rowOfLink(id);
    if (row < 0) {
        if (ok && m_pipeline) m_pipeline->releaseDownload(id);
        return;
    }

    if (ok) {
        m_model->setDownloaded(row, path, title);
        queueForTranscription(row);
    } else {
        LOG_WARN(QString("Link download failed (row %1)").arg(row));
        m_model->setFailed(row, error);
        ++m_linkFailed;
        m_lastLinkError = error;
    }

    // 这一轮链接都处理完了再汇总提示，批量添加时不会连弹
    if (m_model->count(FileTask::State::Downloading) == 0 && m_linkFailed > 0) {
        const int failed = m_linkFailed;
        const QString lastError = m_lastLinkError;
        m_linkFailed = 0;
        m_lastLinkError.clear();
        m_statusLabel->setText(tr("%1 links failed to download").arg(failed));
        emit errorOccurred(QStringLiteral("链接下载失败"),
                           failed > 1 ? QStringLiteral("%1 个链接下载失败，最后一个原因：%2").arg(failed).arg(lastError)
                                      : lastError);
    }
}

void FileTranscribeWidget::setDictating(bool dictating)
{
    m_dictating = dictating;
    if (dictating) {
        m_startQueue.setDictating(true);
        return;
    }
    // 推迟一拍才算结束，让切换语言后的重开听写先开始；核对翻译模型刚好在这一拍里回来也不能抢先
    QTimer::singleShot(0, this, [this]() {
        if (m_dictating) return;
        m_startQueue.setDictating(false);
        startQueued();
    });
}

void FileTranscribeWidget::queueForTranscription(int row)
{
    if (m_busy) {
        if (!m_cancelled) {
            m_runRows << row;
            ++m_fileTotal;
        }
        return;
    }
    m_startQueue.add(m_model->index(row));
    startQueued();
}

void FileTranscribeWidget::addFiles(const QStringList& paths)
{
    if (paths.isEmpty()) return;
    const int added = m_model->addPaths(paths);
    if (added == 0) {
        m_statusLabel->setText(tr("No new files added"));
        return;
    }
    // 转录中追加的文件会在当前队列清空后并入本批
    if (m_busy) m_fileTotal += added;
    m_statusLabel->setText(tr("Added %1 files").arg(added));
}

QList<int> FileTranscribeWidget::selectedRows() const
{
    QList<int> rows;
    for (const QModelIndex& idx : m_list->selectionModel()->selectedRows())
        rows << idx.row();
    std::sort(rows.begin(), rows.end());
    return rows;
}

void FileTranscribeWidget::removeSelected()
{
    if (m_busy) return;
    const QList<int> rows = selectedRows();
    if (m_pipeline) {
        for (int row : rows) {
            if (m_model->task(row).linkId != 0) m_pipeline->cancelDownload(m_model->task(row).linkId);
        }
    }
    for (int row : rows) discardVocals(row);
    m_model->removeRows(rows);
}

void FileTranscribeWidget::discardVocals(int row)
{
    const QString path = m_model->task(row).vocalsPath;
    if (!path.isEmpty()) QFile::remove(path);
}

void FileTranscribeWidget::clearAll()
{
    if (m_busy) return;
    if (m_pipeline) m_pipeline->cancelDownloads();
    for (int row = 0; row < m_model->rowCount(); ++row) discardVocals(row);
    m_model->clear();
    m_statusLabel->clear();
}

void FileTranscribeWidget::clearCache()
{
    // 转录中文件正被读取，下载中目录正被写入，都不能删
    if (m_busy || m_model->count(FileTask::State::Downloading) > 0) return;

    const QString linkDir = AppPaths::linkDownloadsDir();
    const QString vocalsDir = AppPaths::separatedDir();
    const qint64 freed = directorySize(linkDir) + directorySize(vocalsDir);
    const bool ok = QDir(linkDir).removeRecursively() & QDir(vocalsDir).removeRecursively();
    m_model->dropCachedFiles(linkDir);
    updatePreview();
    updateButtons();

    if (!ok) {
        LOG_WARN(QString("Clear cache incomplete: %1, %2").arg(linkDir, vocalsDir));
        emit errorOccurred(QStringLiteral("清理缓存失败"), QStringLiteral("部分文件正被占用，请稍后再试"));
        return;
    }
    LOG_INFO(QString("File transcription cache cleared, freed %1 bytes").arg(freed));
    m_statusLabel->setText(tr("Cache cleared, freed %1").arg(QLocale().formattedDataSize(freed)));
}

void FileTranscribeWidget::showContextMenu(const QPoint& pos)
{
    const QModelIndex idx = m_list->indexAt(pos);
    if (!idx.isValid()) return;
    if (!m_list->selectionModel()->isSelected(idx))
        m_list->setCurrentIndex(idx);

    QMenu menu(this);
    QAction* retry = menu.addAction(tr("Re-transcribe"));
    QAction* remove = menu.addAction(tr("Remove"));
    menu.addSeparator();
    QAction* clear = menu.addAction(tr("Clear All"));
    retry->setEnabled(!m_busy);
    remove->setEnabled(!m_busy);
    clear->setEnabled(!m_busy);

    const QAction* chosen = menu.exec(m_list->viewport()->mapToGlobal(pos));
    // 右键重新转录要包含已完成的；工具栏的"开始"不重跑已完成的，所以 runnableRows 默认跳过它们
    if (chosen == retry) runCandidates(selectedRows(), true);
    else if (chosen == remove) removeSelected();
    else if (chosen == clear) clearAll();
}

void FileTranscribeWidget::updatePreview()
{
    const QModelIndex idx = m_list->currentIndex();
    if (!idx.isValid()) {
        m_previewTitle->setText(tr("Transcription"));
        m_preview->clear();
        m_previewPath.clear();
        m_copyBtn->setEnabled(false);
        updateTranslationPreview(nullptr, false);
        return;
    }

    const FileTask& t = m_model->task(idx.row());
    m_previewTitle->setText(t.displayName());
    const QString text = t.state == FileTask::State::Failed ? t.error
                         : m_timestampCheck->isChecked() ? buildTimestampedText(t.cues) : t.text;
    // 链接任务下载完成前没有路径，用链接区分"是不是同一条"
    const QString previewKey = t.path.isEmpty() ? t.url : t.path;
    const bool sameFile = previewKey == m_previewPath;
    setPreviewText(m_preview, text, sameFile);
    updateTranslationPreview(&t, sameFile);
    m_previewPath = previewKey;
    m_copyBtn->setEnabled(!t.text.isEmpty());
}

void FileTranscribeWidget::updateTranslationPreview(const FileTask* task, bool sameFile)
{
    // 翻译设置开着，或已有任务带译文（设置后来关了也要能看、能导出）时才显示译文栏
    bool anyTranslation = false;
    for (int row = 0; row < m_model->rowCount() && !anyTranslation; ++row)
        anyTranslation = m_model->task(row).hasTranslation();
    const bool visible = anyTranslation || m_translationActive;
    m_translationPreview->setVisible(visible);
    m_copyTranslationBtn->setVisible(visible);
    m_exportTranslationCheck->setVisible(visible);
    m_copyTranslationBtn->setEnabled(task && task->hasTranslation());

    const QString text = task && task->state != FileTask::State::Failed
                             ? plainOutput(*task, true) : QString();
    setPreviewText(m_translationPreview, text, sameFile);
}

void FileTranscribeWidget::updateButtons()
{
    bool hasRunnable = false;
    const QList<int> selected = selectedRows();
    if (selected.isEmpty()) {
        hasRunnable = m_model->count(FileTask::State::Pending) > 0 || m_model->count(FileTask::State::Failed) > 0;
    } else {
        for (int row : selected) {
            const auto state = m_model->task(row).state;
            if (state != FileTask::State::Done && state != FileTask::State::Downloading) { hasRunnable = true; break; }
        }
    }

    m_addBtn->setEnabled(true);
    m_clearCacheBtn->setEnabled(!m_busy && m_model->count(FileTask::State::Downloading) == 0);
    if (m_busy) {
        m_transcribeBtn->setText(m_cancelled ? tr("Cancelling...") : tr("Cancel"));
        m_transcribeBtn->setEnabled(!m_cancelled);
    } else {
        m_transcribeBtn->setText(tr("Transcribe"));
        m_transcribeBtn->setEnabled(hasRunnable);
    }

    int selectedDone = 0;
    for (int row : selected) {
        if (m_model->task(row).state == FileTask::State::Done) ++selectedDone;
    }
    const int exportCount = selectedDone > 0 ? selectedDone : m_model->count(FileTask::State::Done);
    m_exportBtn->setText(selectedDone > 0 ? tr("Export Selected (%1)").arg(exportCount)
                                          : tr("Export All (%1)").arg(exportCount));
    m_exportBtn->setEnabled(exportCount > 0 && (m_exportTxtCheck->isChecked() || m_exportSrtCheck->isChecked()));
}

void FileTranscribeWidget::setBusy(bool busy)
{
    const bool changed = m_busy != busy;
    m_busy = busy;
    updateAnimTimer();
    updateButtons();
    if (changed) emit busyChanged(busy);
}

void FileTranscribeWidget::transcribeClicked()
{
    QList<int> candidates;
    const QList<int> selected = selectedRows();
    if (!selected.isEmpty()) {
        candidates = selected;
    } else {
        for (int row = 0; row < m_model->rowCount(); ++row) {
            const auto state = m_model->task(row).state;
            if (state == FileTask::State::Pending || state == FileTask::State::Failed) candidates << row;
        }
    }
    runCandidates(candidates);
}

void FileTranscribeWidget::runCandidates(const QList<int>& candidates, bool includeDone)
{
    // 要在 runnableRows 之前拦：清过缓存的链接会在那里清掉已转好的文字、重新下载
    if (blockedByMissingModel()) return;
    startRun(runnableRows(candidates, includeDone));
}

bool FileTranscribeWidget::blockedByMissingModel()
{
    if (m_config->backend != AsrBackendKind::Sherpa || ModelRegistry::IsSelectedInstalled(m_config->sherpa)) return false;
    // 横条模式下主窗口藏着，弹出的提示看不见，状态栏也要写
    m_statusLabel->setText(tr("The recognition model is not downloaded yet, download it in Transcription Settings"));
    const auto notice = notInstalledNotice(m_config->sherpa);
    emit errorOccurred(notice.title, notice.cause);
    return true;
}

QList<int> FileTranscribeWidget::runnableRows(const QList<int>& candidates, bool includeDone)
{
    QList<int> rows;
    for (int row : candidates) {
        const FileTask& t = m_model->task(row);
        if (t.state == FileTask::State::Downloading) continue;
        if (t.state == FileTask::State::Done && !includeDone) continue;
        if (t.isLink() && (t.path.isEmpty() || !QFile::exists(t.path))) {
            m_model->restartDownload(row);
            enqueueDownload(row);
            continue;
        }
        rows << row;
    }
    return rows;
}

void FileTranscribeWidget::startRun(const QList<int>& rows)
{
    if (m_busy) return;
    for (int row : rows) m_startQueue.add(m_model->index(row));
    startQueued();
}

void FileTranscribeWidget::startQueued()
{
    if (m_busy || !m_transcription || !m_startQueue.beginCheck()) return;

    // 翻译模型失效时整批文件译文都会失败，开始前先拦下；列表拿不到则照常开始
    QPointer<FileTranscribeWidget> self(this);
    m_transcription->checkTranslationModel([self](ModelCheck check, const QString& model) {
        if (self) self->onTranslationModelChecked(check, model);
    }, true);
}

void FileTranscribeWidget::onTranslationModelChecked(ModelCheck check, const QString& model)
{
    const QList<int> rows = m_startQueue.finishCheck();
    if (rows.isEmpty()) return;
    if (check == ModelCheck::Missing) {
        // 横条模式下主窗口藏着，弹出的提示看不见，状态栏也要写
        m_statusLabel->setText(tr("The translation model is not available, choose another one in Settings"));
        emit errorOccurred(QStringLiteral("翻译模型不可用"), missingModelMessage(model));
        return;
    }
    beginRun(rows);
}

void FileTranscribeWidget::beginRun(const QList<int>& candidates)
{
    // 链接下完自动开始的没查过，用户点的也可能在核对翻译模型期间改了设置；要赶在下面清掉原有结果之前
    if (blockedByMissingModel()) return;

    QList<int> rows;
    for (int row : candidates) {
        const FileTask& t = m_model->task(row);
        if (t.state == FileTask::State::Downloading) continue;
        // 等待期间清了缓存：重新下载，下完会再排进来。路径还在、文件却没了的不在这里重下，交给解码报错：
        // 文件要是每次一下完就被别的程序删掉，会没完没了地下载
        if (t.isLink() && t.path.isEmpty()) {
            m_model->restartDownload(row);
            enqueueDownload(row);
            continue;
        }
        rows << row;
    }
    if (rows.isEmpty()) return;

    for (int row : rows) {
        discardVocals(row);
        m_model->reset(row);
    }

    m_runRows = rows;
    m_run = {};
    m_runWatermark = m_model->rowCount();
    m_fileTotal = rows.size();
    m_fileDone = 0;
    m_okCount = m_failedCount = m_noSpeechCount = 0;
    m_lastError.clear();
    m_cancelled = false;
    m_translationErrorShown = false;
    m_translationActive = m_transcription->fileTranslationActive();
    m_openFolderBtn->hide();
    setBusy(true);
    m_transcription->setFileMode(true);
    startNextFile();
}

void FileTranscribeWidget::collectAppendedRows()
{
    for (int row = m_runWatermark; row < m_model->rowCount(); ++row) {
        if (m_model->task(row).state == FileTask::State::Pending) m_runRows << row;
    }
    m_runWatermark = m_model->rowCount();
}

void FileTranscribeWidget::startNextFile()
{
    if (m_cancelled) { finishAll(); return; }
    if (m_runRows.isEmpty()) collectAppendedRows();
    if (m_runRows.isEmpty()) { finishAll(); return; }

    m_currentRow = m_runRows.takeFirst();
    m_fileActive = true;
    m_model->markStarted(m_currentRow);
    m_statusLabel->setText(tr("Processing file %1/%2").arg(m_fileDone + 1).arg(m_fileTotal));
    m_list->scrollTo(m_model->index(m_currentRow));
    const FileTask& task = m_model->task(m_currentRow);
    FileTranscriptionPipeline::Job job{m_currentRow, task.runToken, task.path, *m_config,
                                       m_separateCheck->isChecked(), m_run.settled()};
    job.config.sherpa = m_run.startFile(m_config->sherpa, m_config->backend == AsrBackendKind::Sherpa);
    m_transcription->setFileRecognition(job.config.backend, job.config.sherpa.languageModel);
    emit localModelInUse(m_run.holdsModel());
    // 开始后、模型定下之前，用户可能又改选了没下载的
    if (m_run.loadsSelected() && !ModelRegistry::IsSelectedInstalled(job.config.sherpa)) {
        onPipelineFileFinished(m_currentRow, FileTranscriptionPipeline::Outcome::Failed,
                               notInstalledNotice(job.config.sherpa).cause);
        return;
    }
    if (!m_pipeline || !m_pipeline->start(job))
        onPipelineFileFinished(m_currentRow, FileTranscriptionPipeline::Outcome::Failed,
                               QStringLiteral("无法启动文件转录"));
}

void FileTranscribeWidget::onPipelineStateChanged(int row, FileTranscriptionPipeline::State state,
                                                  int done, int total)
{
    if (row != m_currentRow || !m_fileActive) return;
    if (state == FileTranscriptionPipeline::State::Decoding) {
        m_model->setState(row, FileTask::State::Decoding);
    } else if (state == FileTranscriptionPipeline::State::DownloadingModel) {
        m_model->setStageProgress(row, FileTask::State::DownloadingModel, done, total);
    } else if (state == FileTranscriptionPipeline::State::Separating) {
        m_model->setStageProgress(row, FileTask::State::Separating, done, total);
    } else if (state == FileTranscriptionPipeline::State::Transcribing) {
        m_run.progress(done);
        m_model->setProgress(row, done, total);
    }
}

void FileTranscribeWidget::onPipelineSegmentReady(int row, const SubtitleCue& cue, const QString& text)
{
    if (row != m_currentRow || !m_fileActive) return;
    m_model->appendText(row, text);
    m_model->appendCue(row, cue);
}

void FileTranscribeWidget::onPipelineTranslationReady(quint64 runToken, int cue,
                                                       const QString& language, const QString& text)
{
    m_model->setCueTranslation(runToken, cue, language, text);
}

void FileTranscribeWidget::onTranslationFailed(quint64 runToken, const QString& cause)
{
    bool currentRun = false;
    for (int row = 0; row < m_model->rowCount(); ++row) {
        if (m_model->task(row).runToken == runToken) {
            currentRun = true;
            break;
        }
    }
    if (!currentRun) return;
    LOG_WARN("File translation failed, see the entries above");
    if (m_translationErrorShown) return;
    m_translationErrorShown = true;
    emit errorOccurred(QStringLiteral("部分内容翻译失败"), cause);
}

void FileTranscribeWidget::onPipelineFileFinished(int row, FileTranscriptionPipeline::Outcome outcome,
                                                  const QString& error)
{
    if (row != m_currentRow || !m_fileActive) return;
    if (outcome == FileTranscriptionPipeline::Outcome::Failed)
        LOG_ERROR(QString("File transcription failed: %1").arg(m_model->task(row).path));

    switch (outcome) {
    case FileTranscriptionPipeline::Outcome::Done:
        finishFile(FileTask::State::Done);
        break;
    case FileTranscriptionPipeline::Outcome::Failed:
        finishFile(FileTask::State::Failed, error);
        break;
    case FileTranscriptionPipeline::Outcome::NoSpeech:
        finishFile(FileTask::State::NoSpeech);
        break;
    case FileTranscriptionPipeline::Outcome::Cancelled:
        finishFile(FileTask::State::Pending);
        break;
    }
}

void FileTranscribeWidget::cancel()
{
    m_cancelled = true;
    m_runRows.clear();
    m_statusLabel->setText(tr("Cancelling..."));
    updateButtons();
    if (m_pipeline) m_pipeline->cancel();
}

void FileTranscribeWidget::finishFile(FileTask::State state, const QString& error)
{
    if (!m_fileActive) return;
    m_fileActive = false;
    ++m_fileDone;

    switch (state) {
    case FileTask::State::Done:
        ++m_okCount;
        m_model->setState(m_currentRow, FileTask::State::Done);
        break;
    case FileTask::State::Failed:
        ++m_failedCount;
        m_lastError = error;
        m_model->setFailed(m_currentRow, error);
        break;
    case FileTask::State::NoSpeech:
        ++m_noSpeechCount;
        m_model->setState(m_currentRow, FileTask::State::NoSpeech);
        break;
    default:
        m_model->reset(m_currentRow);
        break;
    }
    m_currentRow = -1;

    // 延后一拍再开始下一个：避免在解码器/Future 的信号回调里重入解码器
    QTimer::singleShot(0, this, &FileTranscribeWidget::startNextFile);
}

void FileTranscribeWidget::finishAll()
{
    m_transcription->setFileMode(false);
    if (m_run.usedLocal()) m_sherpa->resumeIdleTimer();

    if (m_cancelled)
        m_statusLabel->setText(tr("Cancelled"));
    else
        m_statusLabel->setText(tr("Finished: %1 succeeded, %2 failed, %3 no speech")
                                   .arg(m_okCount).arg(m_failedCount).arg(m_noSpeechCount));
    const bool hasFailure = m_failedCount > 0 && !m_cancelled;
    const int failed = m_failedCount;
    const QString lastError = m_lastError;
    const bool batch = m_fileTotal > 1;
    setBusy(false);
    emit localModelInUse(false);

    // 批量时错误只汇总弹一次，避免同一原因（如 Key 未配置）连弹 N 次
    if (hasFailure) {
        emit errorOccurred(QStringLiteral("文件转录失败"),
                           batch ? QStringLiteral("%1 个文件转录失败，最后一个错误：%2").arg(failed).arg(lastError)
                                 : lastError);
    }
}


void FileTranscribeWidget::copyPreview()
{
    const QModelIndex idx = m_list->currentIndex();
    if (!idx.isValid()) return;
    QGuiApplication::clipboard()->setText(plainOutput(m_model->task(idx.row()), false));
    m_statusLabel->setText(tr("Copied to clipboard"));
}

void FileTranscribeWidget::copyTranslation()
{
    const QModelIndex idx = m_list->currentIndex();
    if (!idx.isValid()) return;
    QGuiApplication::clipboard()->setText(plainOutput(m_model->task(idx.row()), true));
    m_statusLabel->setText(tr("Copied to clipboard"));
}

// 预览、复制、导出 txt 共用，时间戳跟随同一个勾选
QString FileTranscribeWidget::plainOutput(const FileTask& task, bool translation) const
{
    if (m_timestampCheck->isChecked()) return buildTimestampedText(translation ? task.translatedCues() : task.cues);
    return translation ? task.translatedText() : task.text;
}

bool FileTranscribeWidget::writeTextFile(const QString& path, const QString& text)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    f.write(text.toUtf8());
    return true;
}

void FileTranscribeWidget::exportResults()
{
    QList<int> rows;
    for (int row : selectedRows()) {
        if (m_model->task(row).state == FileTask::State::Done) rows << row;
    }
    if (rows.isEmpty()) {
        for (int row = 0; row < m_model->rowCount(); ++row) {
            if (m_model->task(row).state == FileTask::State::Done) rows << row;
        }
    }
    if (rows.isEmpty()) return;

    // 链接任务的音频在临时目录里，用完即删，不适合作为默认导出位置
    const FileTask& first = m_model->task(rows.first());
    const QString defaultDir = first.isLink() ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                                              : QFileInfo(first.path).absolutePath();
    const QString startDir = m_lastExportDir.isEmpty() ? defaultDir : m_lastExportDir;
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Choose Export Folder"), startDir);
    if (dir.isEmpty()) return;

    QStringList exts;
    if (m_exportTxtCheck->isChecked()) exts << QStringLiteral("txt");
    if (m_exportSrtCheck->isChecked()) exts << QStringLiteral("srt");

    int written = 0;
    int failed = 0;
    // 隐藏时说明没有译文可导出，不看它的勾选状态
    const bool withTranslation = m_exportTranslationCheck->isChecked() && !m_exportTranslationCheck->isHidden();
    for (int row : std::as_const(rows)) {
        const FileTask& t = m_model->task(row);
        const bool translated = withTranslation && t.hasTranslation();
        const QString lang = t.translationLang.isEmpty() ? QStringLiteral("translated") : t.translationLang;
        QStringList allExts = exts;
        if (translated) {
            for (const QString& ext : std::as_const(exts)) allExts << lang + QLatin1Char('.') + ext;
        }
        const QString base = uniqueExportBase(dir, exportBaseName(t), allExts);
        for (const QString& ext : std::as_const(allExts)) {
            const bool isTranslation = ext.contains(QLatin1Char('.'));
            const bool srt = ext.endsWith(QLatin1String("srt"));
            const QString text = srt ? buildSrt(isTranslation ? t.translatedCues() : t.cues)
                                     : plainOutput(t, isTranslation);
            if (writeTextFile(QDir(dir).filePath(base + QLatin1Char('.') + ext), text)) ++written;
            else ++failed;
        }
    }

    m_lastExportDir = dir;
    m_statusLabel->setText(failed > 0 ? tr("Exported %1 files to %2, %3 failed").arg(written).arg(dir).arg(failed)
                                      : tr("Exported %1 files to %2").arg(written).arg(dir));
    m_openFolderBtn->show();
}

// 链接任务用标题当主名（临时文件名只是视频 id），并去掉文件名不能含的字符
QString FileTranscribeWidget::exportBaseName(const FileTask& task)
{
    const QString fallback = QFileInfo(task.path).completeBaseName();
    if (!task.isLink() || task.title.isEmpty()) return fallback;

    QString name;
    for (const QChar c : task.title) {
        name += (c.unicode() < 0x20 || QStringLiteral("\\/:*?\"<>|").contains(c)) ? QLatin1Char('_') : c;
    }
    name = name.trimmed();
    while (name.endsWith(QLatin1Char('.'))) name.chop(1);   // Windows 不允许文件名以点结尾
    if (name.size() > 80) name = name.left(80).trimmed();
    return name.isEmpty() ? fallback : name;
}

// 同一音频的 txt 与 srt 共用一个主名：只要任一格式的目标已存在就整体换号，
// 避免出现"a.txt 与 a (2).srt"这种配不上对的文件
QString FileTranscribeWidget::uniqueExportBase(const QString& dir, const QString& base, const QStringList& exts)
{
    auto taken = [&](const QString& name) {
        for (const QString& ext : exts) {
            if (QFile::exists(QDir(dir).filePath(name + QLatin1Char('.') + ext))) return true;
        }
        return false;
    };
    QString name = base;
    for (int i = 2; taken(name); ++i) name = QStringLiteral("%1 (%2)").arg(base).arg(i);
    return name;
}
