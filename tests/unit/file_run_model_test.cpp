#include <gtest/gtest.h>
#include "services/FileRunModel.h"

namespace {
SherpaConfig picked(const QString& model)
{
    SherpaConfig c;
    c.localModelRepoId = model;
    return c;
}
// 开始一个文件，返回它用的模型
QString start(FileRunModel& run, const QString& current, bool local = true)
{
    const QString model = run.startFile(picked(current), local).localModelRepoId;
    run.progress(0);
    return model;
}
}

TEST(FileRunModelTest, ModelIsSettledByTheFirstSegment)
{
    FileRunModel run;
    EXPECT_EQ(start(run, "A"), "A");
    EXPECT_FALSE(run.settled());
    run.progress(1);
    EXPECT_TRUE(run.settled());
    EXPECT_EQ(start(run, "B"), "A");
    EXPECT_TRUE(run.settled());
}

// 所选模型加载不了，前面的文件一段也没转出：改选能用的，后面的文件要用新选的
TEST(FileRunModelTest, RepickAfterAFailedFileTakesEffect)
{
    FileRunModel run;
    EXPECT_EQ(start(run, "broken"), "broken");
    run.loadFailed();
    EXPECT_EQ(start(run, "good"), "good");
    run.progress(1);
    EXPECT_EQ(start(run, "other"), "good");
}

// 显卡版加载失败、由留着的旧模型转出了结果：不能把整批定在旧模型上
TEST(FileRunModelTest, ResultsFromTheKeptOldModelDoNotSettle)
{
    FileRunModel run;
    start(run, "gpu");
    run.loadFailed();
    run.progress(1);
    EXPECT_FALSE(run.settled());
    EXPECT_EQ(start(run, "good"), "good");
    run.progress(1);
    EXPECT_TRUE(run.settled());
}

// 文件开始前就在途的加载失败了，与这个文件要的模型无关
TEST(FileRunModelTest, EarlierLoadFailureDoesNotCount)
{
    FileRunModel run;
    run.startFile(picked("A"), true);
    run.loadFailed();
    run.progress(0);
    run.progress(1);
    EXPECT_TRUE(run.settled());
}

TEST(FileRunModelTest, CloudFilesSettleNothing)
{
    FileRunModel run;
    start(run, "A", false);
    EXPECT_FALSE(run.local());
    run.progress(1);
    EXPECT_FALSE(run.settled());
    EXPECT_EQ(start(run, "B"), "B");
    EXPECT_TRUE(run.local());
}
