#include <gtest/gtest.h>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <cstdlib>
#include <stdexcept>
#include "sherpa/ModelLoadCheck.h"

namespace {
// 与 sherpa 的识别器一样：Get() 返回底层句柄，创建失败时为空
struct Offline {
    const void* handle = nullptr;
    const void* Get() const { return handle; }
};
struct Online {
    const void* handle = nullptr;
    const void* Get() const { return handle; }
};
using Recognizer = std::variant<std::monostate, std::unique_ptr<Offline>, std::unique_ptr<Online>>;
const int kHandle = 0;

class ModelFilesTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        ASSERT_TRUE(dir.isValid());
        put("model.int8.onnx", "weights");
        put("decoder.onnx.data", "weights");
        put("small.en-tokens.txt", "a 0");
        put("tokenizer/merges.txt", "a b");
        put("tokenizer/vocab.json", R"({"a":0,"\u0120b":1})");
        put("tokenizer/tokenizer_config.json", R"({"added_tokens_decoder":{}})");
        // 和识别无关的文件，坏了也不该拦
        put("README.md", "");
        put("test_wavs/transcript.txt", "");
        put("configuration.json", "{");
    }
    void put(const QString& name, const QByteArray& content)
    {
        QDir().mkpath(QFileInfo(dir.filePath(name)).path());
        QFile f(dir.filePath(name));
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write(content);
    }
    QString damaged() const { return QDir(dir.path()).relativeFilePath(ModelLoadCheck::damagedFile(dir.path())); }
    QTemporaryDir dir;
};
}

TEST(ModelLoadCheckTest, RecognizerWithHandleIsUsable)
{
    EXPECT_TRUE(ModelLoadCheck::usable(Recognizer(std::make_unique<Offline>(Offline{ &kHandle }))));
    EXPECT_TRUE(ModelLoadCheck::usable(Recognizer(std::make_unique<Online>(Online{ &kHandle }))));
}

// 缺模型文件或 tokens.txt：sherpa 不抛异常，识别器对象在，里面是空的
TEST(ModelLoadCheckTest, EmptyShellIsNotUsable)
{
    EXPECT_FALSE(ModelLoadCheck::usable(Recognizer(std::make_unique<Offline>())));
    EXPECT_FALSE(ModelLoadCheck::usable(Recognizer(std::make_unique<Online>())));
}

// 模型文件被截断：创建时抛异常，什么也没得到
TEST(ModelLoadCheckTest, NothingCreatedIsNotUsable)
{
    EXPECT_FALSE(ModelLoadCheck::usable(Recognizer()));
    EXPECT_FALSE(ModelLoadCheck::usable(Recognizer(std::unique_ptr<Offline>())));
}

TEST(ModelLoadCheckTest, DamagedModelNoticeSaysWhereToReinstall)
{
    const auto n = ModelLoadCheck::failureNotice(false, QStringLiteral("中文"), QStringLiteral("SenseVoice"));
    EXPECT_EQ(n.title, QStringLiteral("识别模型加载失败"));
    for (const QString& part : { QStringLiteral("可能已损坏"), QStringLiteral("转录设置"), QStringLiteral("“中文”"),
                                 QStringLiteral("卸载 SenseVoice"), QStringLiteral("重新下载") })
        EXPECT_TRUE(n.cause.contains(part)) << qPrintable(part);
}

// 显卡初始化失败和模型文件无关，重下模型没有用
TEST(ModelLoadCheckTest, CudaFailureKeepsItsOwnNotice)
{
    const auto n = ModelLoadCheck::failureNotice(true, QStringLiteral("中文"), QStringLiteral("Qwen3"));
    EXPECT_EQ(n.title, QStringLiteral("GPU 加速初始化失败"));
    EXPECT_TRUE(n.cause.contains(QStringLiteral("CUDA")));
    EXPECT_FALSE(n.cause.contains(QStringLiteral("重新下载")));
}

TEST(ModelLoadCheckTest, NotInstalledNoticeSaysWhichModelAndWhatToDo)
{
    const auto n = ModelLoadCheck::notInstalledNotice(QStringLiteral("日语"), QStringLiteral("Qwen3"));
    EXPECT_EQ(n.title, QStringLiteral("识别模型还没下载好"));
    for (const QString& part : { QStringLiteral("“日语”"), QStringLiteral("Qwen3 还没有下载好"), QStringLiteral("转录设置"),
                                 QStringLiteral("正在下载的等它下完"), QStringLiteral("改选已下载的模型") })
        EXPECT_TRUE(n.cause.contains(part)) << qPrintable(part);
}

namespace {
int same(const void*, const void*) { return 0; }
int throwing(const void*, const void*) { throw std::runtime_error("Protobuf parsing failed."); }
int throwingOther(const void*, const void*) { throw 1; }
}

// bsearch 是现成的 C 接口，比较函数里抛的异常要穿过它，与标点模型被截断时 sherpa 的 C 接口抛异常是一回事。
// 直接调用再 catch，在 MSVC 的 Release 版里接不住、测试程序会中止
TEST(ModelLoadCheckTest, ExceptionThroughCFunctionBecomesNull)
{
    const int key = 1;
    const int items[] = { 1 };
    QString error;
    EXPECT_EQ(ModelLoadCheck::callGuarded(error, &bsearch, &key, items, 1, sizeof(int), &same), items);
    EXPECT_EQ(error, QString());

    EXPECT_EQ(ModelLoadCheck::callGuarded(error, &bsearch, &key, items, 1, sizeof(int), &throwing), nullptr);
    EXPECT_EQ(error, QStringLiteral("Protobuf parsing failed."));

    error.clear();
    EXPECT_EQ(ModelLoadCheck::callGuarded(error, &bsearch, &key, items, 1, sizeof(int), &throwingOther), nullptr);
    EXPECT_FALSE(error.isEmpty());
}

// 标点模型在列表里没有自己的一行：要说清去哪点，也要说识别没坏，免得用户去卸载识别模型
TEST(ModelLoadCheckTest, PunctuationNoticeSaysHowToRedownload)
{
    const auto n = ModelLoadCheck::punctFailureNotice();
    EXPECT_EQ(n.title, QStringLiteral("标点模型加载失败"));
    for (const QString& part : { QStringLiteral("可能已损坏"), QStringLiteral("识别不受影响"), QStringLiteral("转录设置"),
                                 QStringLiteral("点一下正在用的模型"), QStringLiteral("重新下载标点模型"), QStringLiteral("约 280 MB") })
        EXPECT_TRUE(n.cause.contains(part)) << qPrintable(part);
    EXPECT_FALSE(n.cause.contains(QStringLiteral("卸载")));
}

TEST(ModelLoadCheckTest, PunctuationDownloadsWhenMissingAndUsed)
{
    EXPECT_TRUE(ModelLoadCheck::punctNeedsDownload(true, false, false, false));
    EXPECT_FALSE(ModelLoadCheck::punctNeedsDownload(true, true, false, false));
    EXPECT_FALSE(ModelLoadCheck::punctNeedsDownload(false, false, false, false));
}

// 坏了的点哪个模型都重下：用到它的可能是听对方说话那条通道，自己用的模型未必需要它
TEST(ModelLoadCheckTest, BrokenPunctuationDownloadsWhicheverModelIsClicked)
{
    EXPECT_TRUE(ModelLoadCheck::punctNeedsDownload(true, true, true, false));
    EXPECT_TRUE(ModelLoadCheck::punctNeedsDownload(false, true, true, false));
}

// 下载和解压期间再点，不能再下一份
TEST(ModelLoadCheckTest, PunctuationIsNotDownloadedTwice)
{
    EXPECT_FALSE(ModelLoadCheck::punctNeedsDownload(true, false, false, true));
    EXPECT_FALSE(ModelLoadCheck::punctNeedsDownload(true, true, true, true));
}

TEST_F(ModelFilesTest, IntactModelPasses)
{
    EXPECT_EQ(ModelLoadCheck::damagedFile(dir.path()), QString());
}

// tokens.txt 是空的时 sherpa 照样加载成功，识别恒为空
TEST_F(ModelFilesTest, EmptyFilesAreDamaged)
{
    for (const QString& name : { QStringLiteral("model.int8.onnx"), QStringLiteral("decoder.onnx.data"),
                                 QStringLiteral("small.en-tokens.txt"), QStringLiteral("tokenizer/merges.txt"),
                                 QStringLiteral("tokenizer/tokenizer_config.json") }) {
        QFile f(dir.filePath(name));
        ASSERT_TRUE(f.open(QIODevice::ReadOnly));
        const QByteArray original = f.readAll();
        f.close();
        put(name, "");
        EXPECT_EQ(damaged(), name);
        put(name, original);
    }
    EXPECT_EQ(ModelLoadCheck::damagedFile(dir.path()), QString());
}

// 分词器 JSON 残缺时 sherpa 会直接退出整个程序，必须在加载前拦下
TEST_F(ModelFilesTest, TruncatedTokenizerJsonIsDamaged)
{
    for (const QString& name : { QStringLiteral("tokenizer/vocab.json"), QStringLiteral("tokenizer/tokenizer_config.json"),
                                 QStringLiteral("tokenizer/tokenizer.json") }) {
        put(name, R"({"a":0,"b)");
        EXPECT_EQ(damaged(), name);
        put(name, R"({"a":0})");
    }
}
