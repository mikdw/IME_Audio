#include <gtest/gtest.h>

#include "sherpa/PunctModelState.h"

TEST(PunctModelStateTest, DownloadsWhenMissingAndUsed)
{
    PunctModelState s;
    EXPECT_TRUE(s.needsDownload(true, false));
    EXPECT_FALSE(s.needsDownload(true, true));
    EXPECT_FALSE(s.needsDownload(false, false));
    EXPECT_FALSE(s.needsDownload(false, true));
}

// 坏了的点哪个模型都重下：用到它的可能是听对方说话那条通道，自己用的模型未必需要它
TEST(PunctModelStateTest, BrokenDownloadsWhicheverModelIsClicked)
{
    PunctModelState s;
    s.loadFinished(false);
    EXPECT_TRUE(s.needsDownload(true, true));
    EXPECT_TRUE(s.needsDownload(false, true));
    EXPECT_TRUE(s.needsDownload(false, false));   // 坏文件被用户自己删了
}

// 下载和解压期间再点，不能再下一份
TEST(PunctModelStateTest, NotDownloadedTwice)
{
    PunctModelState s;
    s.installStarted();
    EXPECT_FALSE(s.needsDownload(true, false));
    s.loadFinished(false);
    EXPECT_FALSE(s.needsDownload(true, true));
}

TEST(PunctModelStateTest, InstalledIsNoLongerBroken)
{
    PunctModelState s;
    s.loadFinished(false);
    s.installStarted();
    s.installFinished(true);
    EXPECT_FALSE(s.needsDownload(true, true));
    EXPECT_FALSE(s.needsDownload(false, true));
}

// 下载或解压失败后还能再试；只有听对方说话用标点时也一样
TEST(PunctModelStateTest, FailedInstallCanBeRetried)
{
    PunctModelState s;
    s.loadFinished(false);
    s.installStarted();
    s.installFinished(false);
    EXPECT_TRUE(s.needsDownload(false, true));

    PunctModelState missing;
    missing.installStarted();
    missing.installFinished(false);
    EXPECT_TRUE(missing.needsDownload(true, false));
}

// 用户自己拷回好文件，加载成功后就不用再下了
TEST(PunctModelStateTest, LoadingSuccessfullyClearsBroken)
{
    PunctModelState s;
    s.loadFinished(false);
    EXPECT_FALSE(s.loadFinished(true));
    EXPECT_FALSE(s.needsDownload(false, true));
}

TEST(PunctModelStateTest, SameBrokenFileIsReportedOnce)
{
    PunctModelState s;
    EXPECT_FALSE(s.loadFinished(true));
    EXPECT_TRUE(s.loadFinished(false));
    EXPECT_FALSE(s.loadFinished(false));

    // 重新下载失败，再加载还是它：已经提示过下载失败
    s.installStarted();
    s.installFinished(false);
    EXPECT_FALSE(s.loadFinished(false));

    // 换上新文件后又坏了，是另一回事
    s.installStarted();
    s.installFinished(true);
    EXPECT_TRUE(s.loadFinished(false));
}
