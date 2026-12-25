// 测试用的假 Ollama：同一个程序既当"用户的 Ollama"也当"专用服务"。
//   FAKE_OLLAMA_LOG      启动和收到的请求逐行追加到这里（JSON）
//   FAKE_OLLAMA_STORE    模型清单（名字 → /api/show 的回复），create / delete 会改它
//   FAKE_OLLAMA_CONTROL  行为开关（JSON），每次用到时重读
// 设了 LLAMA_ARG_CACHE_RAM 的实例是专用服务，回复里自称 dedicated，否则是 user
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <csignal>
#include <memory>

namespace {
QJsonObject readJson(const char* var) {
    QFile f(qEnvironmentVariable(var));
    return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject{};
}

void writeStore(const QJsonObject& store) {
    QSaveFile f(qEnvironmentVariable("FAKE_OLLAMA_STORE"));   // 测试进程可能同时在读
    if (f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(store).toJson()) > 0) f.commit();
}

QString role() {
    return qEnvironmentVariableIsSet("LLAMA_ARG_CACHE_RAM") ? QStringLiteral("dedicated") : QStringLiteral("user");
}

// 开关默认只作用于专用服务；"user_" 前缀的作用于用户那个
QJsonValue control(const QString& key) {
    return readJson("FAKE_OLLAMA_CONTROL").value(role() == QLatin1String("user") ? "user_" + key : key);
}

void log(QJsonObject entry) {
    entry.insert("role", role());
    entry.insert("pid", QCoreApplication::applicationPid());
    QFile f(qEnvironmentVariable("FAKE_OLLAMA_LOG"));
    if (f.open(QIODevice::WriteOnly | QIODevice::Append))
        f.write(QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n');
}

void reply(QTcpSocket* socket, int status, const QJsonObject& body) {
    const QByteArray data = QJsonDocument(body).toJson(QJsonDocument::Compact);
    socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\n"
                  "Connection: close\r\nContent-Length: " + QByteArray::number(data.size()) + "\r\n\r\n" + data);
    socket->disconnectFromHost();
}

QString mainBlob(const QJsonObject& show) {
    static const QRegularExpression re(QStringLiteral("FROM (.*sha256-([0-9a-f]{64}))"));
    return re.match(show.value("modelfile").toString()).captured(1);
}

void handle(QTcpSocket* socket, const QByteArray& method, const QString& path, const QJsonObject& body) {
    log({ {"event", "request"}, {"method", QString::fromLatin1(method)}, {"path", path}, {"body", body} });
    QJsonObject store = readJson("FAKE_OLLAMA_STORE");
    const QString model = body.value("model").toString();

    // 真 Ollama 用错方法会回 405
    const QByteArray expected = path == "/api/version" || path == "/api/tags" ? "GET" : path == "/api/delete" ? "DELETE" : "POST";
    if (method != expected) {
        reply(socket, 405, { {"error", "method not allowed"} });
        return;
    }
    if (path == "/api/version") {
        if (control("never_ready").toBool()) reply(socket, 503, {});
        else reply(socket, 200, { {"version", "0.0.0"} });
    } else if (path == "/api/tags") {
        QJsonArray models;
        for (const QString& name : store.keys())
            models.append(QJsonObject{ {"name", name}, {"remote_host", store.value(name).toObject().value("remote_host")} });
        reply(socket, 200, { {"models", models} });
    } else if (path == "/api/show") {
        int status = 200;
        QJsonObject answer = store.value(model).toObject();
        if (control("show_fail").toString() == model) {
            status = 500;
            answer = { {"error", "boom"} };
        } else if (!store.contains(model)) {
            status = 404;
            answer = { {"error", "model '" + model + "' not found"} };
        }
        const QString slowModel = control("show_delay_model").toString();   // 空：都延迟
        QTimer::singleShot(slowModel.isEmpty() || slowModel == model ? control("show_delay_ms").toInt() : 0, socket,
                           [socket, status, answer]() { reply(socket, status, answer); });
    } else if (path == "/api/create") {
        if (control("create_fail").toBool()) {
            reply(socket, 500, { {"error", "create failed"} });
            return;
        }
        const QString sha = body.value("files").toObject().value("model.gguf").toString().mid(7);
        for (const QString& name : store.keys()) {
            const QJsonObject original = store.value(name).toObject();
            const QString blob = mainBlob(original);
            if (!blob.endsWith(sha)) continue;
            const QString tmpl = control("variant_template").toString(original.value("template").toString());
            store.insert(model, QJsonObject{
                {"modelfile", "FROM " + blob + "\nTEMPLATE " + tmpl + "\n" + control("variant_extra").toString()},
                {"template", tmpl},
                {"model_info", original.value("model_info")},
            });
            writeStore(store);
            reply(socket, 200, { {"status", "success"} });
            return;
        }
        reply(socket, 400, { {"error", "unknown blob"} });
    } else if (path == "/api/delete") {
        store.remove(model);
        writeStore(store);
        reply(socket, 200, {});
    } else if (path == "/api/chat" && control("chat_no_think").toBool() && body.contains("think")) {
        reply(socket, 400, { {"error", "unknown field think"} });
    } else if (path == "/api/chat") {
        int status = control("chat_status").toInt(200);
        if (control("chat_fail_model").toString() == model) status = 500;
        if (control("chat_reject_model").toString() == model) status = 400;
        const QJsonObject answer = status == 200
            ? QJsonObject{ {"message", QJsonObject{ {"content", role() + ":" + model} }} }
            : QJsonObject{ {"error", "request failed"} };
        const QString slowModel = control("chat_delay_model").toString();   // 空：都延迟
        int delay = slowModel.isEmpty() || slowModel == model ? control("chat_delay_ms").toInt() : 0;
        if (control("chat_serial").toBool()) {   // 像真 Ollama 那样一句一句地答
            static qint64 busyUntil = 0;
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            busyUntil = qMax(busyUntil, now) + delay;
            delay = int(busyUntil - now);
        }
        QTimer::singleShot(delay, socket, [socket, status, answer]() {
            log({ {"event", "answered"} });
            reply(socket, status, answer);
        });
    } else {
        reply(socket, 200, { {"done", true} });
    }
}
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const bool runner = QFileInfo(QString::fromLocal8Bit(argv[0])).fileName() == QLatin1String("llama-server");
    if (control("ignore_term").toBool()) std::signal(SIGTERM, SIG_IGN);
    if (runner) {
        // 兜底：测试异常中断时也不长期残留
        QTimer::singleShot(60000, &app, &QCoreApplication::quit);
        return app.exec();
    }
    if (app.arguments().value(1) != QLatin1String("serve")) return 2;

    const QString host = qEnvironmentVariable("OLLAMA_HOST");
    const int port = host.section(':', -1).toInt();
    // 绝不占用真 Ollama 的端口
    if (!host.startsWith("127.0.0.1:") || port <= 0 || port == 11434) return 2;

    QJsonObject env;
    for (const char* name : { "OLLAMA_HOST", "LLAMA_ARG_CACHE_RAM", "OLLAMA_NOPRUNE", "OLLAMA_MODELS" })
        if (qEnvironmentVariableIsSet(name)) env.insert(name, qEnvironmentVariable(name));
    log({ {"event", "start"}, {"env", env} });
    if (control("exit_on_start").toBool()) return 1;

    QProcess llama;
    if (control("llama_child").toBool()) {
        llama.setStandardInputFile(QProcess::nullDevice());
        llama.setStandardOutputFile(QProcess::nullDevice());
        llama.setStandardErrorFile(QProcess::nullDevice());
        llama.start(QCoreApplication::applicationDirPath() + "/llama-server", QStringList{});
        if (llama.waitForStarted()) log({ {"event", "llama"}, {"child", llama.processId()} });
    }

    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, port)) return 1;
    log({ {"event", "listening"} });
    QObject::connect(&server, &QTcpServer::newConnection, &app, [&server]() {
        while (QTcpSocket* socket = server.nextPendingConnection()) {
            auto buffer = std::make_shared<QByteArray>();
            auto handled = std::make_shared<bool>(false);
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, buffer, handled]() {
                buffer->append(socket->readAll());
                const int end = buffer->indexOf("\r\n\r\n");
                if (end < 0 || *handled) return;
                int length = 0;
                const QList<QByteArray> lines = buffer->left(end).split('\n');
                for (const QByteArray& line : lines)
                    if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                if (buffer->size() < end + 4 + length) return;
                *handled = true;
                const QList<QByteArray> first = lines.first().split(' ');
                handle(socket, first.value(0), QString::fromLatin1(first.value(1)),
                       QJsonDocument::fromJson(buffer->mid(end + 4, length)).object());
            });
        }
    });
    QTimer::singleShot(60000, &app, &QCoreApplication::quit);
    const int code = app.exec();
    llama.kill();
    llama.waitForFinished();
    return code;
}
