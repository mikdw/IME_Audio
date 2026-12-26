#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QFileInfo>
#include <archive.h>
#include <archive_entry.h>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QPointer>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThread>
#include <filesystem>
#include <memory>
#include <system_error>
#include <QString>
#ifndef Q_OS_WIN
#include <csignal>
#include <sys/resource.h>
#endif

#include "utils/ExtractTool.h"
#include "utils/ProcessManager.h"

// Helper: create N files in dir, then tar them into archivePath.
// Returns the number of regular files placed inside the archive.
static int makeTarArchive(const QString& dir, const QString& archivePath, int n)
{
    QDir d(dir);
    for (int i = 0; i < n; ++i) {
        QFile f(d.filePath(QString("file_%1.txt").arg(i)));
        EXPECT_TRUE(f.open(QIODevice::WriteOnly));
        f.write(QByteArray("hello ").append(QByteArray::number(i)));
        f.close();
    }
    QProcess tar;
    tar.setProgram("tar");
    tar.setArguments({ "cf", archivePath, "-C", dir, "." });
    tar.start();
    EXPECT_TRUE(tar.waitForFinished(30000));
    EXPECT_EQ(tar.exitCode(), 0);
    return n;
}

class ExtractProgressTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (!qApp) {
            static int argc = 1;
            static char* argv[] = { const_cast<char*>("tests"), nullptr };
            m_app = new QCoreApplication(argc, argv);
        }
    }
    QCoreApplication* m_app = nullptr;
};

// 用 libarchive 自己写档，保证测试不依赖系统 tar / bzip2（这正是要回归的那条路径）
enum class Pack { TarBz2, TarGz, Zip };

static bool writeArchive(const QString& path, Pack pack, const QList<QPair<QString, QByteArray>>& files)
{
    archive* a = archive_write_new();
    switch (pack) {
    case Pack::TarBz2: archive_write_set_format_pax_restricted(a); archive_write_add_filter_bzip2(a); break;
    case Pack::TarGz:  archive_write_set_format_pax_restricted(a); archive_write_add_filter_gzip(a);  break;
    case Pack::Zip:    archive_write_set_format_zip(a); break;
    }
    if (archive_write_open_filename(a, QFile::encodeName(path).constData()) != ARCHIVE_OK) {
        archive_write_free(a);
        return false;
    }
    for (const auto& f : files) {
        archive_entry* e = archive_entry_new();
        archive_entry_set_pathname(e, f.first.toUtf8().constData());
        archive_entry_set_size(e, f.second.size());
        archive_entry_set_filetype(e, AE_IFREG);
        archive_entry_set_perm(e, 0644);
        archive_write_header(a, e);
        archive_write_data(a, f.second.constData(), size_t(f.second.size()));
        archive_entry_free(e);
    }
    archive_write_free(a);
    return true;
}

static QByteArray readAllBytes(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

TEST_F(ExtractProgressTest, ExtractsEveryPackFormatWithoutExternalTools) {
    const QList<QPair<Pack, QString>> packs = {
        { Pack::TarBz2, "a.tar.bz2" }, { Pack::TarGz, "a.tar.gz" }, { Pack::Zip, "a.zip" } };
    for (const auto& [pack, name] : packs) {
        QTemporaryDir tmp;
        ASSERT_TRUE(tmp.isValid());
        const QString archive = tmp.filePath(name);
        const QByteArray payload(300 * 1024, 'x');
        ASSERT_TRUE(writeArchive(archive, pack, { { "model/tokens.txt", "abc" }, { "model/big.bin", payload } })) << name.toStdString();

        const QString dest = tmp.filePath("out");
        QString error;
        ASSERT_TRUE(ExtractTool::extractAll(archive, dest, true, nullptr, &error)) << name.toStdString() << ": " << error.toStdString();
        // 单层包裹目录会被剥掉
        EXPECT_EQ(readAllBytes(dest + "/tokens.txt"), QByteArray("abc")) << name.toStdString();
        EXPECT_EQ(readAllBytes(dest + "/big.bin"), payload) << name.toStdString();
        EXPECT_FALSE(QFileInfo::exists(archive)) << "archive should be removed after success";
    }
}

TEST_F(ExtractProgressTest, ProgressIsMonotonicPermilleEndingAtThousand) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString archive = tmp.filePath("p.tar.bz2");
    // 随机数据压不动，保证压缩包足够大、数据块回调多次
    QByteArray noisy(2 * 1024 * 1024, 0);
    for (int i = 0; i < noisy.size(); ++i) noisy[i] = char((i * 2654435761u) >> 13);
    ASSERT_TRUE(writeArchive(archive, Pack::TarBz2, { { "d/a.bin", noisy } }));

    int last = -1, calls = 0, total = 0;
    ASSERT_TRUE(ExtractTool::extractAll(archive, tmp.filePath("out"), false,
        [&](const ExtractProgress& p) { EXPECT_GE(p.current, last); last = p.current; total = p.total; ++calls; }));
    EXPECT_GE(calls, 2);
    EXPECT_EQ(total, 1000);
    EXPECT_EQ(last, 1000);
}

TEST_F(ExtractProgressTest, RejectsPathTraversalEntry) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString archive = tmp.filePath("evil.tar.gz");
    ASSERT_TRUE(writeArchive(archive, Pack::TarGz, { { "../evil.txt", "pwned" } }));

    QString error;
    EXPECT_FALSE(ExtractTool::extractAll(archive, tmp.filePath("out"), true, nullptr, &error));
    EXPECT_FALSE(error.isEmpty());
    EXPECT_FALSE(QFileInfo::exists(tmp.filePath("evil.txt")));
    EXPECT_TRUE(QFileInfo::exists(archive)) << "failed extraction must keep the archive";
}

TEST_F(ExtractProgressTest, CorruptArchiveReportsReadableError) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString archive = tmp.filePath("bad.tar.bz2");
    QFile f(archive);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write(QByteArray(4096, 'z'));
    f.close();

    QString error;
    EXPECT_FALSE(ExtractTool::extractAll(archive, tmp.filePath("out"), true, nullptr, &error));
    EXPECT_FALSE(error.isEmpty());
    EXPECT_FALSE(QFileInfo::exists(tmp.filePath("out"))) << "half-made destination should be cleaned";
}

TEST_F(ExtractProgressTest, DeployFiltersByNameAndPrefix) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString archive = tmp.filePath("rt.tar.bz2");
    ASSERT_TRUE(writeArchive(archive, Pack::TarBz2, {
        { "lib/onnxruntime_providers_cuda.dll", "cuda" }, { "lib/other.dll", "no" }, { "lib/readme.txt", "no" } }));

    ExtractOptions opts;
    opts.destinationDir = tmp.filePath("app");
    opts.filter = [](const QFileInfo& fi) { return fi.fileName().startsWith("onnxruntime_providers_"); };
    QString error;
    ASSERT_TRUE(ExtractTool::extractAndDeploy(archive, opts, &error)) << error.toStdString();
    EXPECT_TRUE(QFileInfo::exists(opts.destinationDir + "/onnxruntime_providers_cuda.dll"));
    EXPECT_FALSE(QFileInfo::exists(opts.destinationDir + "/other.dll"));
    EXPECT_FALSE(QFileInfo::exists(opts.destinationDir + "/readme.txt"));
}

// 模型安装的真实形态：目标目录 models/X 事先建好，压缩包顶层目录也叫 X，里面还有子目录。
// 必须摊平成 models/X/<文件>，否则 sherpa 在 models/X 下找不到模型文件，识别器悄悄失效、转录恒为空。
TEST_F(ExtractProgressTest, PrecreatedTargetWithSameNamedWrapperIsFlattened) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString archive = tmp.filePath("m.tar.bz2");
    const QByteArray payload(2 * 1024 * 1024, 'q');
    ASSERT_TRUE(writeArchive(archive, Pack::TarBz2, {
        { "model-x/conv_frontend.onnx", payload }, { "model-x/decoder.int8.onnx", payload },
        { "model-x/tokenizer/vocab.json", "{}" }, { "model-x/test_wavs/a.wav", "w" }, { "model-x/README.md", "r" } }));

    const QString dest = tmp.filePath("models/model-x");
    ASSERT_TRUE(QDir().mkpath(dest));
    QString error;
    ASSERT_TRUE(ExtractTool::extractAll(archive, dest, true, nullptr, &error)) << error.toStdString();
    EXPECT_TRUE(QFileInfo::exists(dest + "/conv_frontend.onnx"));
    EXPECT_TRUE(QFileInfo::exists(dest + "/tokenizer/vocab.json"));
    EXPECT_FALSE(QFileInfo::exists(dest + "/model-x")) << "wrapper directory must not remain nested";
}

// 回归：安装流程会先在目标目录建 .installing 标记，解压时它和包裹目录同时存在。
// 标记不能算作"目录里还有别的东西"，否则不摊平，模型留在 X/X/ 下，转录恒为空。
TEST_F(ExtractProgressTest, InstallMarkerDoesNotPreventFlatteningWrapper) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString archive = tmp.filePath("m.tar.bz2");
    ASSERT_TRUE(writeArchive(archive, Pack::TarBz2, { { "model-x/conv_frontend.onnx", "c" }, { "model-x/tokenizer/vocab.json", "{}" } }));

    const QString dest = tmp.filePath("models/model-x");
    ASSERT_TRUE(QDir().mkpath(dest));
    { QFile marker(dest + "/.installing"); ASSERT_TRUE(marker.open(QIODevice::WriteOnly)); }
    QString error;
    ASSERT_TRUE(ExtractTool::extractAll(archive, dest, true, nullptr, &error)) << error.toStdString();
    EXPECT_TRUE(QFileInfo::exists(dest + "/conv_frontend.onnx"));
    EXPECT_TRUE(QFileInfo::exists(dest + "/tokenizer/vocab.json"));
    EXPECT_FALSE(QFileInfo::exists(dest + "/model-x"));
    EXPECT_TRUE(QFileInfo::exists(dest + "/.installing")) << "marker belongs to the installer, must stay until markComplete";
}

TEST_F(ExtractProgressTest, FlattenRepairsAlreadyNestedInstallButOnlyForMatchingName) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString dir = tmp.filePath("model-x");
    ASSERT_TRUE(QDir().mkpath(dir + "/model-x/tokenizer"));
    { QFile f(dir + "/model-x/conv_frontend.onnx"); ASSERT_TRUE(f.open(QIODevice::WriteOnly)); f.write("c"); }
    { QFile f(dir + "/model-x/tokenizer/vocab.json"); ASSERT_TRUE(f.open(QIODevice::WriteOnly)); f.write("{}"); }

    EXPECT_FALSE(ExtractTool::flattenWrapper(dir, "other-name")) << "legit single sub-directory layouts must be left alone";
    EXPECT_TRUE(QFileInfo::exists(dir + "/model-x/conv_frontend.onnx"));

    EXPECT_TRUE(ExtractTool::flattenWrapper(dir, "model-x"));
    EXPECT_TRUE(QFileInfo::exists(dir + "/conv_frontend.onnx"));
    EXPECT_TRUE(QFileInfo::exists(dir + "/tokenizer/vocab.json"));
    EXPECT_FALSE(QFileInfo::exists(dir + "/model-x"));
    EXPECT_FALSE(ExtractTool::flattenWrapper(dir, "model-x")) << "already flat: nothing to do";
}

// 回归 macOS CI：目标路径的祖先是符号链接时（/var -> /private/var，QTemporaryDir 默认在 /var/folders），
// libarchive 的 SECURE_SYMLINKS 会逐段 lstat 并拒绝写入。解压前必须把目标目录规范化成真实路径。
TEST_F(ExtractProgressTest, DestinationUnderSymlinkedAncestorIsAccepted) {
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    const QString realDir = tmp.filePath("real");
    ASSERT_TRUE(QDir().mkpath(realDir));
    const QString link = tmp.filePath("link");
    // Qt 的 QFile::link 在 Windows 上权限不足时会退化为 .lnk 快捷方式（不是真正的符号链接），
    // 这里用 C++17 filesystem 直接建目录符号链接，才和 macOS /var 的情形一致。
#ifdef Q_OS_WIN
    const std::filesystem::path fsReal(realDir.toStdWString());
    const std::filesystem::path fsLink(link.toStdWString());
#else
    const std::filesystem::path fsReal(QFile::encodeName(realDir).constData());
    const std::filesystem::path fsLink(QFile::encodeName(link).constData());
#endif
    std::error_code linkError;
    std::filesystem::create_directory_symlink(fsReal, fsLink, linkError);
    if (linkError) GTEST_SKIP() << "symlink unavailable: " << linkError.message();

    const QString archive = tmp.filePath("s.tar.bz2");
    ASSERT_TRUE(writeArchive(archive, Pack::TarBz2, { { "d/payload.bin", QByteArray(4096, 'p') } }));

    const QString dest = link + "/out";
    QString error;
    ASSERT_TRUE(ExtractTool::extractAll(archive, dest, true, nullptr, &error)) << error.toStdString();
    EXPECT_EQ(readAllBytes(realDir + "/out/payload.bin"), QByteArray(4096, 'p'));
    EXPECT_EQ(readAllBytes(link + "/out/payload.bin"), QByteArray(4096, 'p'));
}

static void writeModel(const QString& dir, const QByteArray& bytes)
{
    ASSERT_TRUE(QDir().mkpath(dir));
    QFile f(dir + "/model.onnx");
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write(bytes);
}

TEST_F(ExtractProgressTest, ReplaceDirSwapsInTheNewFiles) {
    QTemporaryDir tmp;
    const QString target = tmp.filePath("punct");
    writeModel(target, "broken");
    writeModel(target + ".old", "left over from an interrupted swap");
    writeModel(target + ".new", "good");

    EXPECT_TRUE(ExtractTool::replaceDir(target + ".new", target));
    EXPECT_EQ(readAllBytes(target + "/model.onnx"), QByteArray("good"));
    EXPECT_EQ(QDir(tmp.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot), QStringList{ "punct" });

    // 首次安装：还没有旧目录
    const QString fresh = tmp.filePath("fresh");
    writeModel(fresh + ".new", "good");
    EXPECT_TRUE(ExtractTool::replaceDir(fresh + ".new", fresh));
    EXPECT_EQ(readAllBytes(fresh + "/model.onnx"), QByteArray("good"));
}

static QStringList dirsIn(const QTemporaryDir& tmp)
{
    return QDir(tmp.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
}

// 换不成时，原有的文件要原样回来，新的那份不留在旁边
TEST_F(ExtractProgressTest, FailedReplaceDirKeepsTheOldFiles) {
    QTemporaryDir tmp;
    const QString target = tmp.filePath("punct");
    writeModel(target, "old");

    EXPECT_FALSE(ExtractTool::replaceDir(tmp.filePath("missing"), target));
    EXPECT_EQ(readAllBytes(target + "/model.onnx"), QByteArray("old"));

    // 旧目录挪不开：.old 的位置被一个文件占着
    QFile blocker(target + ".old");
    ASSERT_TRUE(blocker.open(QIODevice::WriteOnly));
    blocker.close();
    writeModel(target + ".new", "good");
    EXPECT_FALSE(ExtractTool::replaceDir(target + ".new", target));
    EXPECT_EQ(readAllBytes(target + "/model.onnx"), QByteArray("old"));
    EXPECT_EQ(dirsIn(tmp), QStringList{ "punct" });
}

// 上次换到一半退出，只剩 .old：这次又换不成的话，它要回到原位
TEST_F(ExtractProgressTest, ReplaceDirRestoresAnInterruptedSwap) {
    QTemporaryDir tmp;
    const QString target = tmp.filePath("punct");
    writeModel(target + ".old", "old");

    EXPECT_FALSE(ExtractTool::replaceDir(tmp.filePath("missing"), target));
    EXPECT_EQ(readAllBytes(target + "/model.onnx"), QByteArray("old"));
}

TEST_F(ExtractProgressTest, ExtractReplacingSwapsInAGoodArchive) {
    QTemporaryDir tmp;
    const QString target = tmp.filePath("punct"), archive = tmp.filePath("a.tar.bz2");
    writeModel(target, "broken");
    ASSERT_TRUE(writeArchive(archive, Pack::TarBz2, { { "wrapper/model.onnx", "good" }, { "wrapper/README.md", "x" } }));

    QString error;
    EXPECT_TRUE(ExtractTool::extractReplacing(archive, target, "model.onnx", nullptr, &error)) << qPrintable(error);
    EXPECT_EQ(readAllBytes(target + "/model.onnx"), QByteArray("good"));
    EXPECT_EQ(dirsIn(tmp), QStringList{ "punct" });
}

// 压缩包坏了，或者里面没有要的文件：原有的文件不动
TEST_F(ExtractProgressTest, ExtractReplacingKeepsTheOldFilesOnBadArchive) {
    QTemporaryDir tmp;
    const QString target = tmp.filePath("punct");
    writeModel(target, "old");

    const QString junk = tmp.filePath("junk.tar.bz2"), missing = tmp.filePath("missing.tar.bz2"), empty = tmp.filePath("empty.tar.bz2");
    QFile f(junk);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write("not an archive");
    f.close();
    ASSERT_TRUE(writeArchive(missing, Pack::TarBz2, { { "wrapper/README.md", "x" }, { "wrapper/tokens.json", "{}" } }));
    ASSERT_TRUE(writeArchive(empty, Pack::TarBz2, { { "wrapper/model.onnx", "" }, { "wrapper/README.md", "x" } }));
    for (const QString& archive : { junk, missing, empty }) {
        QString error;
        EXPECT_FALSE(ExtractTool::extractReplacing(archive, target, "model.onnx", nullptr, &error)) << qPrintable(archive);
        EXPECT_FALSE(error.isEmpty());
        EXPECT_EQ(readAllBytes(target + "/model.onnx"), QByteArray("old"));
        EXPECT_EQ(dirsIn(tmp), QStringList{ "punct" });
    }
}

// 用户把模型目录链接到别处：换的是链接指向的目录，链接留着，换几次都行
TEST_F(ExtractProgressTest, ExtractReplacingFollowsASymlinkedTarget) {
#ifdef Q_OS_WIN
    GTEST_SKIP() << "needs symlink privileges";
#else
    QTemporaryDir tmp;
    writeModel(tmp.filePath("real"), "broken");
    const QString link = tmp.filePath("punct"), archive = tmp.filePath("a.tar.bz2");
    ASSERT_TRUE(QFile::link(tmp.filePath("real"), link));
    for (const QByteArray& bytes : { QByteArray("good"), QByteArray("better") }) {
        ASSERT_TRUE(writeArchive(archive, Pack::TarBz2, { { "wrapper/model.onnx", bytes } }));
        EXPECT_TRUE(ExtractTool::extractReplacing(archive, link, "model.onnx"));
        EXPECT_EQ(readAllBytes(tmp.filePath("real/model.onnx")), bytes);
        EXPECT_TRUE(QFileInfo(link).isSymLink());
        EXPECT_EQ(dirsIn(tmp), (QStringList{ "punct", "real" }));
    }
#endif
}

// 写到一半写不下去（磁盘写满时 libarchive 只返回警告）要算失败，不能拿写了一半的换掉原有的。
// 用单个文件的大小上限来模拟写不下去
TEST_F(ExtractProgressTest, FailedWriteIsNotASuccessfulExtraction) {
#ifdef Q_OS_WIN
    GTEST_SKIP() << "needs RLIMIT_FSIZE";
#else
    QTemporaryDir tmp;
    const QString target = tmp.filePath("punct"), archive = tmp.filePath("a.tar.bz2");
    writeModel(target, "old");
    // 写不下的那个排在最后：后面没有别的文件替它报错
    ASSERT_TRUE(writeArchive(archive, Pack::TarBz2, { { "wrapper/README.md", "x" }, { "wrapper/model.onnx", QByteArray(4 * 1024 * 1024, 'm') } }));

    rlimit before{};
    ASSERT_EQ(getrlimit(RLIMIT_FSIZE, &before), 0);
    const auto oldHandler = std::signal(SIGXFSZ, SIG_IGN);
    rlimit limited = before;
    limited.rlim_cur = 1024 * 1024;
    ASSERT_EQ(setrlimit(RLIMIT_FSIZE, &limited), 0);
    QString error;
    const bool ok = ExtractTool::extractReplacing(archive, target, "model.onnx", nullptr, &error);
    setrlimit(RLIMIT_FSIZE, &before);
    std::signal(SIGXFSZ, oldHandler);

    EXPECT_FALSE(ok);
    EXPECT_FALSE(error.isEmpty());
    EXPECT_EQ(readAllBytes(target + "/model.onnx"), QByteArray("old"));
    EXPECT_EQ(dirsIn(tmp), QStringList{ "punct" });
#endif
}

// 上一层目录也还没有：曾经在找真实路径时死循环
TEST_F(ExtractProgressTest, ExtractReplacingCreatesMissingParents) {
    QTemporaryDir tmp;
    const QString target = tmp.filePath("models/punct"), archive = tmp.filePath("a.tar.bz2");
    ASSERT_TRUE(writeArchive(archive, Pack::TarBz2, { { "wrapper/model.onnx", "good" } }));

    QString error;
    EXPECT_TRUE(ExtractTool::extractReplacing(archive, target, "model.onnx", nullptr, &error)) << qPrintable(error);
    EXPECT_EQ(readAllBytes(target + "/model.onnx"), QByteArray("good"));
}

// 退出程序时任务队列随主窗口析构，解压可能正在进行
class ExtractStopTest : public ExtractProgressTest {
protected:
    // 每个包两个文件，后一个只有解完才会出现
    void SetUp() override {
        ExtractProgressTest::SetUp();
        archive = tmp.filePath("a.tar.bz2");
        ASSERT_TRUE(writeArchive(archive, Pack::TarBz2, { { "wrapper/model.onnx", QByteArray(2 * 1024 * 1024, 'm') }, { "wrapper/last.onnx", "last" } }));
    }

    // 解到第一个文件中间停住，等到析构队列发出停止要求再继续：不靠压缩包大小碰运气
    void quitWhileExtracting(BaseTask* task) {
        auto queue = std::make_unique<TaskQueueManager>();
        QSemaphore extracting;
        QObject::connect(task, &BaseTask::extractProgress, task, [&extracting, calls = 0](int, int) mutable {
            if (++calls != 2) return;
            extracting.release();
            QElapsedTimer waited;
            waited.start();
            while (!QThread::currentThread()->isInterruptionRequested() && waited.elapsed() < 10000) QThread::msleep(1);
        });
        bool succeeded = true;
        QObject::connect(task, &BaseTask::taskFinished, task, [&succeeded](TaskResult r, const QString&) { succeeded = r == TaskResult::Success; });
        queue->addTask(task);
        queue->addTask(queued = new ExtractTask(archive, tmp.filePath("queued")));
        ASSERT_TRUE(extracting.tryAcquire(1, 10000)) << "extraction never started";

        QElapsedTimer quitting;
        quitting.start();
        queue.reset();
        EXPECT_LT(quitting.elapsed(), 5000);
        EXPECT_FALSE(succeeded);
    }

    // 已经写出来的文件，不论在哪一层
    QStringList filesIn(const QString& dir) const {
        QStringList names;
        QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) names << QFileInfo(it.next()).fileName();
        names.sort();
        return names;
    }

    QTemporaryDir tmp;
    QString archive;
    QPointer<ExtractTask> queued;
};

// 普通识别模型：.installing 标记要留着，下次才知道是半成品
TEST_F(ExtractStopTest, StopsAndLeavesTheInstallingMarker) {
    const QString dir = tmp.filePath("model");
    ASSERT_TRUE(QDir().mkpath(dir));
    QFile marker(dir + "/.installing");
    ASSERT_TRUE(marker.open(QIODevice::WriteOnly));
    marker.close();

    quitWhileExtracting(new ExtractTask(archive, dir));
    EXPECT_EQ(filesIn(dir), (QStringList{ ".installing", "model.onnx" }));
    // 要停在文件中间：真实模型单个文件有几百 MB，等它写完就太久了。没写到的部分是 0，文件大小看不出来
    EXPECT_LT(readAllBytes(dir + "/wrapper/model.onnx").count('m'), 1024 * 1024);
    EXPECT_FALSE(QFileInfo::exists(archive)) << "a full download nobody will use again";
    EXPECT_TRUE(queued.isNull());
    EXPECT_FALSE(QFileInfo::exists(tmp.filePath("queued")));
}

TEST_F(ExtractStopTest, StopsWhileReplacingAndKeepsTheOldFiles) {
    writeModel(tmp.filePath("punct"), "old");
    auto* task = new ExtractTask(archive, tmp.filePath("punct"));
    task->setReplacing("model.onnx");

    quitWhileExtracting(task);
    EXPECT_EQ(readAllBytes(tmp.filePath("punct/model.onnx")), QByteArray("old"));
    EXPECT_EQ(filesIn(tmp.path()), QStringList{ "model.onnx" });
    EXPECT_EQ(dirsIn(tmp), QStringList{ "punct" });
}

TEST_F(ExtractStopTest, StopsWhileDeployingAndLeavesNothing) {
    ExtractOptions opts;
    opts.destinationDir = tmp.filePath("app");
    opts.nameFilters = { "*.onnx" };

    quitWhileExtracting(new ExtractExTask(archive, opts));
    EXPECT_TRUE(filesIn(tmp.path()).isEmpty()) << qPrintable(filesIn(tmp.path()).join(", "));
    EXPECT_TRUE(QDir(tmp.path()).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
}
