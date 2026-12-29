#include <QApplication>


class Application : public QApplication {
    Q_OBJECT
public:
    Application(int& argc, char** argv);
    void Initialize();

protected:
    bool event(QEvent* event) override;

private slots:
    void quit();

};