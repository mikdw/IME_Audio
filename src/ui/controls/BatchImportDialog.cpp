#include "BatchImportDialog.h"
#include "ui/controls/UiFont.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

BatchImportDialog::BatchImportDialog(bool translation, const QString& langA, const QString& langB, QWidget* parent)
    : QDialog(parent), m_translation(translation), m_langA(langA), m_langB(langB) {
    setWindowTitle(tr("Batch Import"));
    setMinimumSize(600, 460);

    auto* hint = new QLabel(this);
    hint->setEnabled(false);
    // 顶部只留一行，免得挤占输入框；完整写法放在「?」弹出层里
    hint->setText(translation ? tr("One entry per line: source => translation.")
                              : tr("One entry per line: heard as => write as."));

    // 弹出层：先给一句话规则，再列几种写法，每种配一个能直接照抄的例子；示例是数据，不走翻译
    const auto row = [](const QString& example, const QString& desc) {
        return QStringLiteral("<br>&nbsp;&nbsp;<code>%1</code> &nbsp;— %2").arg(example.toHtmlEscaped(), desc.toHtmlEscaped());
    };
    const QString formatsHtml = (translation
        ? tr("One entry per line, with a separator between the source word and its translation:")
              + row(QStringLiteral("GPU => 显卡"), tr("basic (-> = tab or comma also work)"))
              + row(QStringLiteral("neural network / NN => 神经网络"), tr("several source words: separate with / or comma"))
              + row(QStringLiteral("GPU=>显卡; CPU=>处理器"), tr("several rules on one line: separate with ;"))
              + QStringLiteral("<br>") + tr("You can also paste JSON or an exported TSV.")
        : tr("One entry per line, \"heard as\" => \"write as\":")
              + row(QStringLiteral("青花词 => 青花瓷"), tr("basic (-> = tab or comma also work)"))
              + row(QStringLiteral("兰庭序 / 兰亭续 => 兰亭序"), tr("several ways it is heard: separate with / or comma"))
              + row(QStringLiteral("莫高窟"), tr("a single word: only teaches the recognizer this word"))
              + row(QStringLiteral("水墨化=>水墨画; 古争=>古筝"), tr("several rules on one line: separate with ;"))
              + QStringLiteral("<br>") + tr("You can also paste JSON or an exported TSV."));

    m_edit = new QPlainTextEdit(this);
    // 示例是数据而不是界面文字，不走翻译
    m_edit->setPlaceholderText(translation
        ? QStringLiteral("neural network => 神经网络\nGPU -> 显卡\nlatency = 延迟")
        : QStringLiteral("青花词 => 青花瓷\n兰庭序, 兰亭续 -> 兰亭序\n莫高窟"));
    m_edit->setAcceptDrops(false);

    auto* openBtn = new QPushButton(tr("Open File..."), this);
    m_swap = new QCheckBox(tr("Swap the two columns"), this);
    m_swap->setVisible(translation);
    auto* formatsBtn = new QToolButton(this);
    formatsBtn->setText(QStringLiteral("?"));
    formatsBtn->setToolTip(tr("Formats"));
    UiFont::fixSize(formatsBtn, 20, 20);
    formatsBtn->setStyleSheet(QStringLiteral("QToolButton { border: 1px solid gray; border-radius: %1px; padding: 0px; }"
                                             "QToolButton:hover { border-color: palette(highlight); }")
                                  .arg(UiFont::px(20) / 2));
    // 弹出层本身不能是 QLabel：它重写了鼠标/按键处理，点外面和按 Esc 都关不掉
    auto* formatsPopup = new QFrame(this, Qt::Popup);
    formatsPopup->setFrameShape(QFrame::StyledPanel);
    // 再点一次「?」是收起；不加这句，那次点击会重放给按钮又弹出来
    formatsPopup->setAttribute(Qt::WA_NoMouseReplay);
    auto* formatsLabel = new QLabel(formatsHtml, formatsPopup);
    formatsLabel->setTextFormat(Qt::RichText);
    auto* popupLayout = new QVBoxLayout(formatsPopup);
    popupLayout->addWidget(formatsLabel);
    connect(formatsBtn, &QToolButton::clicked, this, [hint, formatsBtn, formatsPopup]() {
        formatsPopup->adjustSize();
        formatsPopup->move(hint->mapToGlobal(QPoint(0, 0)).x(),
                           formatsBtn->mapToGlobal(QPoint(0, formatsBtn->height() + 4)).y());
        formatsPopup->show();
    });
    auto* hintRow = new QHBoxLayout;
    hintRow->addWidget(hint);
    hintRow->addWidget(formatsBtn);
    hintRow->addStretch();
    auto* tools = new QHBoxLayout;
    tools->addWidget(openBtn);
    tools->addWidget(m_swap);
    tools->addStretch();

    m_summary = new QLabel(this);
    m_issues = new QPlainTextEdit(this);
    m_issues->setReadOnly(true);
    m_issues->setMaximumHeight(UiFont::px(90));
    m_issues->hide();

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttons->button(QDialogButtonBox::Ok)->setText(tr("Import"));

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(hintRow);
    layout->addWidget(m_edit, 1);
    layout->addLayout(tools);
    layout->addWidget(m_summary);
    layout->addWidget(m_issues);
    layout->addWidget(m_buttons);

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(150);
    connect(m_timer, &QTimer::timeout, this, &BatchImportDialog::reparse);
    connect(m_edit, &QPlainTextEdit::textChanged, m_timer, qOverload<>(&QTimer::start));
    connect(openBtn, &QPushButton::clicked, this, &BatchImportDialog::openFile);
    connect(m_swap, &QCheckBox::clicked, this, [this]() { m_swapTouched = true; reparse(); });
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    reparse();
}

void BatchImportDialog::setText(const QString& text) {
    m_edit->setPlainText(text);
    m_timer->stop();
    reparse();
}

bool BatchImportDialog::swapColumns() const {
    return m_translation && m_swap->isChecked();
}

void BatchImportDialog::openFile() {
    const QString path = QFileDialog::getOpenFileName(this, tr("Open File"), QString(),
        tr("Dictionary files (*.json *.tsv *.csv *.txt);;All files (*)"));
    if (path.isEmpty()) return;
    QString error;
    const QString text = GlossaryImport::readTextFile(path, &error);
    if (!error.isEmpty()) {
        m_summary->setText(error);
        return;
    }
    // 文件原文放进编辑框，用户能看到并修改再导入
    setText(text);
}

void BatchImportDialog::reparse() {
    m_parsed = GlossaryImport::parseText(m_edit->toPlainText(), m_translation);

    if (m_translation && !m_swapTouched) {
        const QSignalBlocker blocker(m_swap);
        m_swap->setChecked(GlossaryImport::looksSwapped(m_parsed.entries, m_langA, m_langB));
    }

    const int n = m_parsed.entries.size();
    const int bad = m_parsed.issues.size();
    QString text = tr("%1 entries recognised").arg(n);
    if (bad > 0) text += tr(" · %1 lines skipped").arg(bad);
    if (m_translation && m_swap->isChecked()) text += tr(" · columns will be swapped");
    m_summary->setText(text);

    QStringList lines;
    for (const GlossaryImport::Issue& issue : m_parsed.issues.mid(0, 50)) {
        lines << (issue.line > 0 ? tr("Line %1: %2 (%3)").arg(issue.line).arg(issue.text.left(60), issue.reason)
                                 : tr("%1 (%2)").arg(issue.text.left(60), issue.reason));
    }
    if (bad > 50) lines << tr("... and %1 more").arg(bad - 50);
    m_issues->setPlainText(lines.join('\n'));
    m_issues->setVisible(bad > 0);

    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(n > 0);
}
