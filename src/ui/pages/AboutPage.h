#pragma once
#include <QWidget>
#include <memory>

class QLabel;
class QProgressBar;
class QPushButton;
class QTabWidget;
class QTextBrowser;
class QTextEdit;
class UpdateManager;
class UpdateStatusModel;

// @brief 设置窗口的关于页
class AboutPage : public QWidget {
    Q_OBJECT
public:
    explicit AboutPage(QWidget* parent = nullptr);
    ~AboutPage() override;

    void setUpdateManager(UpdateManager* updates);
    // 页面已接管更新提示时，宿主不再显示重复弹窗。
    bool isUserDriven() const;
    // 有崩溃记录时才显示打开它的按钮
    void refreshCrashRecords();

protected:
    void changeEvent(QEvent* event) override;

private:
    void setupUi();
    void retranslateUi();
    void refresh();
    QString loadChangelog() const;
    QString buildLicenseHtml() const;

    UpdateManager* m_updates = nullptr;
    std::unique_ptr<UpdateStatusModel> m_status;

    QLabel* m_iconLabel = nullptr;
    QLabel* m_titleLabel = nullptr;
    QLabel* m_versionLabel = nullptr;
    QPushButton* m_checkBtn = nullptr;
    QPushButton* m_installBtn = nullptr;
    QPushButton* m_crashBtn = nullptr;
    QPushButton* m_aboutQtBtn = nullptr;
    QLabel* m_statusLabel = nullptr;
    QProgressBar* m_progress = nullptr;
    QTabWidget* m_tabs = nullptr;
    QLabel* m_descriptionLabel = nullptr;
    QTextBrowser* m_creditsText = nullptr;
    QTextBrowser* m_licensesText = nullptr;
    QTextEdit* m_changelogText = nullptr;
};
