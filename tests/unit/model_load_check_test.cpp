#include <gtest/gtest.h>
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
