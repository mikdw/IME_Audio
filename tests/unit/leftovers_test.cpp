#include <gtest/gtest.h>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include "utils/Leftovers.h"

namespace {

void touch(const QString& path)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write("x");
}

TEST(LeftoversTest, RemovesOnlyWhatWasNotFinished)
{
    QTemporaryDir dir;
    for (const char* p : { "models/a/model.onnx", "models/a/tokens.txt", "models/b/model.onnx.part", "models/b/tokens.txt",
                           "models/c.new/model.onnx", "tts/v.tar.bz2", "tts/v.partial/x", ".extract_12/lib", "tools/yt-dlp",
                           "models/d/.installing", "models/d/half.onnx", "mine.tar.bz2", "sherpa-onnx-qwen3.tar.bz2" })
        touch(dir.filePath(p));
    EXPECT_EQ(Leftovers::clean({ dir.path(), dir.filePath("missing") }), 7);
    EXPECT_TRUE(QFile::exists(dir.filePath("mine.tar.bz2")));
    EXPECT_TRUE(QFile::exists(dir.filePath("models/a/model.onnx")));
    EXPECT_TRUE(QFile::exists(dir.filePath("models/b/tokens.txt")));
    EXPECT_TRUE(QFile::exists(dir.filePath("tools/yt-dlp")));
    for (const char* p : { "models/b/model.onnx.part", "models/c.new", "tts/v.tar.bz2", "tts/v.partial", ".extract_12", "models/d", "sherpa-onnx-qwen3.tar.bz2" })
        EXPECT_FALSE(QFile::exists(dir.filePath(p))) << p;
    EXPECT_EQ(Leftovers::clean({ dir.path() }), 0);
}

TEST(LeftoversTest, HalfReplacedFolderGetsTheOldOneBack)
{
    QTemporaryDir dir;
    touch(dir.filePath("punct.old/model.onnx"));      // 旧的挪开了，新的还没放好
    touch(dir.filePath("punct.new/half.onnx"));
    touch(dir.filePath("voice/new.onnx"));            // 两个都在：不能确定是谁留的，不动
    touch(dir.filePath("voice.old/old.onnx"));
    Leftovers::clean({ dir.path() });
    EXPECT_TRUE(QFile::exists(dir.filePath("punct/model.onnx")));
    EXPECT_TRUE(QFile::exists(dir.filePath("voice/new.onnx")));
    EXPECT_FALSE(QFile::exists(dir.filePath("punct.old")));
    EXPECT_FALSE(QFile::exists(dir.filePath("punct.new")));
    EXPECT_TRUE(QFile::exists(dir.filePath("voice.old/old.onnx")));
}

TEST(LeftoversTest, DoesNotFollowLinks)
{
    QTemporaryDir dir;
    QTemporaryDir other;
    touch(other.filePath("mine.part"));
    ASSERT_TRUE(QFile::link(other.path(), dir.filePath("link")));
    Leftovers::clean({ dir.path() });
    EXPECT_TRUE(QFile::exists(other.filePath("mine.part")));
}

}
