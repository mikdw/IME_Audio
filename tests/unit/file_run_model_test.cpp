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
    run.loadFinished(false);
    EXPECT_EQ(start(run, "good"), "good");
    run.progress(1);
    EXPECT_EQ(start(run, "other"), "good");
}

// 显卡版加载失败、由留着的旧模型转出了结果：不能把整批定在旧模型上
TEST(FileRunModelTest, ResultsFromTheKeptOldModelDoNotSettle)
{
    FileRunModel run;
    start(run, "gpu");
    run.loadFinished(false);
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
    run.loadFinished(false);
    run.progress(0);
    run.progress(1);
    EXPECT_TRUE(run.settled());
}

// 同上，但失败来得更晚：这个文件自己的加载随后成功了
TEST(FileRunModelTest, LateFailureOfAnEarlierLoadDoesNotCount)
{
    FileRunModel run;
    start(run, "A");
    run.loadFinished(false);
    run.loadFinished(true);
    run.progress(1);
    EXPECT_TRUE(run.settled());
}

// 一批里夹着按云端识别开始的文件：定下的模型后面还要用，期间也不能换掉
TEST(FileRunModelTest, SettledModelIsHeldThroughCloudFiles)
{
    FileRunModel run;
    start(run, "A");
    EXPECT_TRUE(run.holdsModel());
    run.progress(1);
    EXPECT_EQ(start(run, "B", false), "A");
    EXPECT_TRUE(run.holdsModel());
}

TEST(FileRunModelTest, CloudFilesSettleNothing)
{
    FileRunModel run;
    start(run, "A", false);
    EXPECT_FALSE(run.holdsModel());
    run.progress(1);
    EXPECT_FALSE(run.settled());
    EXPECT_EQ(start(run, "B"), "B");
    EXPECT_TRUE(run.holdsModel());
}

// 每个本地文件开始时都要确认所选模型装好了；定下之后用的是正装着的那个，用户改选了什么都不用再看
TEST(FileRunModelTest, SelectedModelIsLoadedUntilOneIsSettled)
{
    FileRunModel run;
    start(run, "A");
    EXPECT_TRUE(run.loadsSelected());
    start(run, "not installed");
    EXPECT_TRUE(run.loadsSelected());
    start(run, "A");
    run.progress(1);
    start(run, "not installed");
    EXPECT_FALSE(run.loadsSelected());
}

TEST(FileRunModelTest, CloudFilesLoadNoModel)
{
    FileRunModel run;
    start(run, "not installed", false);
    EXPECT_FALSE(run.loadsSelected());
    start(run, "A");
    EXPECT_TRUE(run.loadsSelected());
}

// 途中改用云端识别，结束时也要知道本地模型用过，好恢复空闲计时
TEST(FileRunModelTest, RemembersThatALocalModelWasUsed)
{
    FileRunModel run;
    start(run, "A", false);
    EXPECT_FALSE(run.usedLocal());
    start(run, "A");
    EXPECT_TRUE(run.usedLocal());
    start(run, "A", false);
    EXPECT_TRUE(run.usedLocal());
    run = {};
    EXPECT_FALSE(run.usedLocal());
}
