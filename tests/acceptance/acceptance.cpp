// 总验收用的软件：真实的主程序（同一份 main 和主窗口），启动后按环境变量 ACCEPT 自己操作、自己弄崩。
// 只由 tools/check_before_pr.py 启动，数据目录在它建的临时文件夹里；不录音，用文件代替麦克风。
#include "pch.h"
#include <QtNetwork>
#include <QtWidgets>
#include <any>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <thread>
#include <variant>

// 验收要伸手到内部（引擎进程号、录音设备），不为它给正式代码加接口
#define private public
#define protected public
#include "app/MainWin.h"
#include "engine/EngineFileAudio.h"
#include "engine/EngineLiveSpeech.h"
#include "engine/EngineRecognizer.h"
#include "services/FileTranscriptionPipeline.h"
#include "services/RecorderService.h"
#include "services/TranscriptionService.h"
#include "services/WorkflowManager.h"
#include "services/interfaces/local_recognizer.h"
#include "ui/models/FileTaskModel.h"
#include "ui/models/TranscriptLineModel.h"
#include "ui/pages/FileTranscribeWidget.h"
#include "ui/pages/LiveTranscriptWidget.h"
#undef private
#undef protected
#include "config/ConfigManager.h"
#include "utils/AppLifecycle.h"
#include "utils/Downloader.h"
#include "utils/ProcessManager.h"

#include <QAudioSource>
#include <QMediaDevices>
#include <csignal>
#include <libproc.h>
#include <unistd.h>

#define main appMain
#include "app/main.cpp"
#undef main

namespace {

QString env(const char* name) { return qEnvironmentVariable(name); }

// 每行一条：<进程号> <内容>，脚本据此判断
void say(const QString& text)
{
    QFile file(AppPaths::dataDir() + "/acceptance.txt");
    file.open(QIODevice::Append);
    file.write(QString("%1 %2\n").arg(getpid()).arg(text).toUtf8());
}

void spin(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

template <class F>
bool until(F done, int ms)
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < ms) spin(10);
    return done();
}

struct FakeMic : QIODevice {
    QByteArray bytes;
    FakeMic() { open(ReadOnly | Unbuffered); }
    qint64 bytesAvailable() const override { return bytes.size() + QIODevice::bytesAvailable(); }
    qint64 readData(char* data, qint64 n) override
    {
        n = std::min<qint64>(n, bytes.size());
        memcpy(data, bytes.constData(), size_t(n));
        bytes.remove(0, n);
        return n;
    }
    qint64 writeData(const char*, qint64) override { return -1; }
    bool isSequential() const override { return true; }
    void feed(const QByteArray& more) { bytes += more; emit readyRead(); }
};

double footprintMb(pid_t pid)
{
    rusage_info_v4 usage{};
    if (proc_pid_rusage(pid, RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t*>(&usage))) return 0;
    return double(usage.ri_phys_footprint) / 1048576.0;
}

double childrenMb()
{
    pid_t children[64];
    double sum = 0;
    for (int i = 0, n = proc_listchildpids(getpid(), children, sizeof children); i < n; ++i) sum += footprintMb(children[i]);
    return sum;
}

[[noreturn]] void crashNow(const QString& how)
{
    say("now " + how);
    AppLifecycle::setActivity(1);
    if (how == "kill") ::kill(getpid(), SIGKILL);
    if (how == "trap") __builtin_trap();
    if (how == "throw") std::thread([] { throw 1; }).join();   // 特意绕过 Background：模拟第三方库自己的线程
    *static_cast<volatile int*>(nullptr) = 1;
    std::abort();
}

class Acceptance {
public:
    explicit Acceptance(MainWin* window) : w(window), page(window->m_transcriptWidget) {}

    void run()
    {
        const QString what = env("ACCEPT");
        // 自动重开的那次会继承同样的环境变量；ONCE 表示这次不要再崩
        if (env("ONCE") == "1" && crashNotice()) report();
        else if (what.startsWith("crash-")) crash(what.mid(6));
        else if (what.startsWith("quit-")) quitDuring(what.mid(5));
        else if (what.startsWith("file")) file(what.mid(5));
        else if (what.startsWith("live")) live(what.mid(5));
        else if (what == "lines") lines();
        else if (what == "soak") soak();
        else report();
    }

private:
    MainWin* w;
    LiveTranscriptWidget* page;
    FakeMic mic;
    QByteArray audio;
    qsizetype audioPos = 0;

    void quit()
    {
        say(QString("quit-at %1").arg(QDateTime::currentMSecsSinceEpoch()));   // 脚本据此量退出用了多久
        w->onQuitApplication();
    }

    static qint64 bytesUnder(const QString& path)
    {
        if (QFileInfo(path).isFile()) return QFileInfo(path).size();
        qint64 sum = 0;
        QDirIterator it(path, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) sum += it.nextFileInfo().size();
        return sum;
    }

    QMessageBox* crashNotice() const
    {
        for (QWidget* top : QApplication::topLevelWidgets())
            if (auto* box = qobject_cast<QMessageBox*>(top)) return box;
        return nullptr;
    }

    // 普通启动（包括自动重开的那次）：说一下恢复了什么。横条模式下点掉提示，软件要还在；再用 Cmd+Q 那条路退出
    void report()
    {
        spin(1500);
        say(QString("started rows=%1").arg(page->m_model->rowCount()));
        if (QMessageBox* box = crashNotice()) {
            say(QString("notice buttons=%1").arg(box->buttons().size()));
            w->hide();
            box->buttons().last()->click();
            spin(1000);
            say("still open after closing the notice");
        }
        QEvent request(QEvent::Quit);   // 系统也是直接送过来，不排队
        QCoreApplication::sendEvent(qApp, &request);
        if (request.isAccepted()) return;
        spin(3000);
        say("QUIT IGNORED");
    }

    void crash(const QString& how)
    {
        const int count = env("COUNT").toInt();
        for (int i = 0; i < count; ++i) {
            page->appendUtterance(QString("sentence %1").arg(i), {}, QDateTime::currentDateTime());
            spin(2);
        }
        crashNow(how);
    }

    void quitDuring(const QString& what)
    {
        const int delay = env("DELAY").toInt();
        std::function<bool()> underway = [] { return true; };   // 要打断的事真的在进行
        if (what == "extract") {
            auto* queue = new TaskQueueManager(w);
            queue->addTask(new ExtractTask(env("ARCHIVE"), AppPaths::sherpaRoot() + "/quit_test"));
            underway = [] { return bytesUnder(AppPaths::sherpaRoot() + "/quit_test") > 0; };
        } else if (what == "download") {
            (new Downloader(w->m_networkManager, w))->start(QUrl(env("URL")), AppPaths::toolsDir() + "/quit_test.bin");
            underway = [] { return bytesUnder(AppPaths::toolsDir() + "/quit_test.bin.part") > 0; };
        } else if (what == "file") {
            until([&] { return w->m_sherpaManager->isModelLoaded(); }, 60000);
            w->m_fileWidget->addFiles(env("FILES").split(QLatin1Char(':')));
            w->m_fileWidget->transcribeClicked();
            underway = [this] { return w->m_fileWidget->isBusy() && static_cast<EngineFileAudio*>(w->m_fileWidget->m_pipeline->m_audio)->enginePid() > 0; };
        } else if (what == "record") {
            if (!startRecording()) return;
        } else if (what == "crash" || what == "hang") {
            QObject::connect(qApp, &QCoreApplication::aboutToQuit, w, [what] {
                say("quitting");
                if (what == "crash") std::abort();
                QThread::sleep(60);
            });
        }
        if (!until(underway, 20000)) say("NOTHING TO INTERRUPT");
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < delay) {
            if (what == "record") feed();
            spin(10);
        }
        page->appendUtterance("last words", {}, QDateTime::currentDateTime());
        quit();
    }

    // ---- 边录边转 ----

    EngineLiveSpeech* liveEngine() const { return static_cast<EngineLiveSpeech*>(w->m_recorderService->liveSpeech()); }
    EngineRecognizer* recognizer() const { return static_cast<EngineRecognizer*>(w->m_sherpaManager); }

    bool startRecording()
    {
        QFile source(env("AUDIO"));
        source.open(QIODevice::ReadOnly);
        audio = source.readAll().mid(44);
        if (!until([&] { return w->m_sherpaManager->isModelLoaded(); }, 60000)) return say("MODEL NOT LOADED"), false;
        AudioRecorderService* recorder = w->m_recorderService;
        if (!recorder->ensureDetectorReady()) return say("DETECTOR NOT READY"), false;
        recorder->m_audioSource = new QAudioSource(QMediaDevices::defaultAudioInput(), QAudioFormat(), recorder);
        recorder->m_audioDevice = &mic;
        recorder->m_needsConversion = false;
        QObject::connect(&mic, &QIODevice::readyRead, recorder, [recorder] { recorder->onAudioDataReady(); });
        w->m_workflow->start();
        return until([&] { return w->m_workflow->state() == WorkflowState::Recording; }, 5000);
    }

    // 送 0.1 秒录音，放完从头再来
    void feed()
    {
        if (audioPos >= audio.size()) audioPos = 0;
        mic.feed(audio.mid(audioPos, 3200));
        audioPos += 3200;
    }

    void live(const QString& fault)
    {
        QObject::connect(w->m_workflow, &WorkflowManager::transcriptionResultReady, w, [](const QString& text) { say("text " + text); });
        QObject::connect(w->m_recorderService, &AudioRecorderService::errorOccurred, w,
                         [](const QString& title, const QString& cause) { say("notice " + title + ": " + cause); });
        if (!startRecording()) return quit();
        const int steps = 2 * int(audio.size() / 3200);
        // 卡住要等超时才发现，按原速放才来得及在录音途中恢复
        const int pace = fault == "hang-live" ? 100 : 33;
        for (int i = 0; i < steps; ++i) {
            feed();
            if (i == steps / 6) {
                if (fault == "kill-live") kill(liveEngine()->enginePid(), SIGKILL);
                if (fault == "hang-live") kill(liveEngine()->enginePid(), SIGSTOP);
                if (fault == "kill-recognizer") kill(recognizer()->enginePid(), SIGKILL);
            }
            spin(pace);
        }
        say("stopping");
        w->m_workflow->stop();
        if (!until([&] { return w->m_workflow->state() == WorkflowState::Idle; }, 60000)) say("NEVER FINISHED");
        spin(500);
        quit();
    }

    static void kill(qint64 pid, int signal)
    {
        if (pid <= 1) return say("NO ENGINE TO HIT");
        ::kill(pid_t(pid), signal);
        say("hit engine");
    }

    // ---- 文件转录 ----

    void file(const QString& fault)
    {
        until([&] { return w->m_sherpaManager->isModelLoaded(); }, 60000);
        FileTranscribeWidget* files = w->m_fileWidget;
        files->addFiles(env("FILES").split(QLatin1Char(':')));
        files->transcribeClicked();
        auto* work = static_cast<EngineFileAudio*>(files->m_pipeline->m_audio);
        if (fault == "kill-decode") {
            until([&] { return work->m_running && work->enginePid() > 0; }, 60000);
            kill(work->enginePid(), SIGKILL);
        } else if (fault == "kill-recognizer") {
            until([&] { return w->m_sherpaManager->isBusy(); }, 60000);
            kill(recognizer()->enginePid(), SIGKILL);
        }
        if (!until([&] { return !files->isBusy(); }, 300000)) say("NEVER FINISHED");
        for (int row = 0; row < files->m_model->rowCount(); ++row) {
            const FileTask& task = files->m_model->task(row);
            QCryptographicHash hash(QCryptographicHash::Md5);
            for (const auto& cue : task.cues) hash.addData(QString("%1-%2 %3\n").arg(cue.startMs).arg(cue.endMs).arg(cue.text).toUtf8());
            say(QString("file state=%1 cues=%2 md5=%3").arg(int(task.state)).arg(task.cues.size()).arg(QString::fromLatin1(hash.result().toHex())));
        }
        quit();
    }

    // ---- 长时间 ----

    void fillLines(int count)
    {
        TranscriptLineModel lines;
        for (int i = 0; i < count; ++i)
            lines.add(QString("This is sentence number %1 of a long meeting with a usual length").arg(i), QTime::currentTime(),
                      QStringLiteral("这是一场很长的会议里的第 %1 句话，长度和平常差不多").arg(i), {}, QStringLiteral("en"));
        page->m_model->restore(lines.serialize());
    }

    // 稿子很长时，加一句话要多久
    void lines()
    {
        fillLines(env("COUNT").toInt());
        spin(500);
        QList<double> times;
        for (int i = 0; i < 30; ++i) {
            QElapsedTimer timer;
            timer.start();
            page->appendUtterance("one more sentence", QStringLiteral("又一句"), QDateTime::currentDateTime());
            QCoreApplication::processEvents();
            times << double(timer.nsecsElapsed()) / 1e6;
        }
        std::sort(times.begin(), times.end());
        say(QString("line-ms median=%1 max=%2").arg(times[times.size() / 2]).arg(times.last()));
        quit();
    }

    // 按 SPEED 倍速连续录 HOURS 小时（按录音时长算），每隔一段弄死一个引擎
    void soak()
    {
        const double speed = env("SPEED").toDouble();
        const qint64 steps = qint64(env("HOURS").toDouble() * 36000);
        const qint64 killEvery = qMax<qint64>(1, env("KILL_EVERY_MIN").toInt() * 600);
        int texts = 0, notices = 0, kills = 0;
        QObject::connect(w->m_workflow, &WorkflowManager::transcriptionResultReady, w, [&](const QString&) { ++texts; });
        QObject::connect(w->m_recorderService, &AudioRecorderService::errorOccurred, w,
                         [&](const QString& title, const QString& cause) { ++notices; say("notice " + title + ": " + cause); });
        if (!startRecording()) return quit();
        qint64 last = 0, worst = 0;
        QElapsedTimer clock;
        clock.start();
        QTimer beat;
        beat.setInterval(5);
        QObject::connect(&beat, &QTimer::timeout, [&] {
            const qint64 now = clock.elapsed();
            worst = std::max(worst, now - last);
            last = now;
        });
        beat.start();
        for (qint64 i = 1; i <= steps; ++i) {
            feed();
            if (i % killEvery == killEvery / 2) {   // 和记录错开，刚重启的引擎内存还没涨起来
                const bool speech = ++kills % 2;
                kill(speech ? liveEngine()->enginePid() : recognizer()->enginePid(), SIGKILL);
            }
            if (i % 6000 == 0 || i == steps) {   // 每 10 分钟录音记一次
                say(QString("soak minutes=%1 rows=%2 texts=%3 kills=%4 notices=%5 main-mb=%6 engines-mb=%7 worst-gap-ms=%8 behind-s=%9")
                        .arg(i / 600).arg(page->m_model->rowCount()).arg(texts).arg(kills).arg(notices)
                        .arg(footprintMb(getpid()), 0, 'f', 0).arg(childrenMb(), 0, 'f', 0).arg(worst)
                        .arg(double(clock.elapsed()) / 1000 - double(i) / 10 / speed, 0, 'f', 1));
                worst = 0;
            }
            const qint64 wait = qint64(double(i) * 100 / speed) - clock.elapsed();
            if (wait > 0) spin(int(wait));
            else QCoreApplication::processEvents();
        }
        w->m_workflow->stop();
        if (!until([&] { return w->m_workflow->state() == WorkflowState::Idle; }, 120000)) say("NEVER FINISHED");
        say(QString("soak-done rows=%1 texts=%2").arg(page->m_model->rowCount()).arg(texts));
        beat.stop();
        quit();
    }
};

void start()
{
    for (QWidget* top : QApplication::topLevelWidgets())
        if (auto* window = qobject_cast<MainWin*>(top)) return Acceptance(window).run();
    say("NO WINDOW");
    _exit(9);
}

// 软件会自己查更新、下载断句模型；验收不联网，只放行本机的假服务器
class OnlyLocalhost : public QNetworkProxyFactory {
public:
    QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery& query) override
    {
        if (query.peerHostName() == QLatin1String("127.0.0.1")) return { QNetworkProxy(QNetworkProxy::NoProxy) };
        return { QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"), 9) };   // 没有人听的端口
    }
};

void scheduleStart()
{
    QNetworkProxyFactory::setApplicationProxyFactory(new OnlyLocalhost);
    if (env("ACCEPT") != "prepare") QTimer::singleShot(300, qApp, start);
}
Q_COREAPP_STARTUP_FUNCTION(scheduleStart)

// 写好设置就退出：识别用 SenseVoice，不注入别的软件，不翻译，不占用用户的快捷键
int prepare(int argc, char* argv[])
{
    Application app(argc, argv);
    AppConfig& config = ConfigManager::instance().config();
    config.sherpa.languageModel = "English";
    config.sherpa.localModelRepoId = QStringLiteral("SenseVoice (多语言)");
    config.liveCaptionEnabled = env("CAPTIONS") == "1";
    config.skipUpdateReminder = true;
    config.hotkey = "Ctrl+Alt+Shift+F11";
    config.polish.translateEnabled = false;
    config.injectToForeground = false;
    config.continuousMode = true;
    config.autoStopEnabled = false;
    return ConfigManager::instance().save() ? 0 : 1;
}

}

int main(int argc, char* argv[])
{
    // 只在脚本建的文件夹里跑，绝不碰用户真实的数据
    const QString box = env("ACCEPT_BOX");
    const auto inBox = [&](const QString& path) { return QFileInfo(path).canonicalFilePath().startsWith(box + '/'); };
    if (box.isEmpty() || !inBox(AppPaths::dataDir())) {
        fprintf(stderr, "run it through tools/check_before_pr.py\n");
        return 9;
    }
    return env("ACCEPT") == "prepare" ? prepare(argc, argv) : appMain(argc, argv);
}
