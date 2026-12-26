#include <gtest/gtest.h>
#include <QStringListModel>

#include "services/FileStartQueue.h"

// 等着开始转录的任务：核对翻译模型期间、听写期间，既不能漏，也不能转两遍、转错行
namespace {

class FileStartQueueTest : public ::testing::Test {
protected:
    void add(int row) { queue.add(QPersistentModelIndex(model.index(row))); }

    QStringListModel model{ QStringList{ "a", "b", "c", "d" } };
    FileStartQueue queue;
};

}

TEST_F(FileStartQueueTest, TasksAddedDuringTheCheckStartTogether) {
    EXPECT_FALSE(queue.beginCheck());   // 没有任务，不用核对
    add(0);
    ASSERT_TRUE(queue.beginCheck());
    add(1);
    EXPECT_FALSE(queue.beginCheck());   // 上一次还没回来
    add(2);
    EXPECT_EQ(queue.finishCheck(), (QList<int>{ 0, 1, 2 }));
    EXPECT_FALSE(queue.beginCheck());

    add(3);
    EXPECT_TRUE(queue.beginCheck());
    EXPECT_EQ(queue.finishCheck(), QList<int>{ 3 });
}

TEST_F(FileStartQueueTest, ATaskIsQueuedOnlyOnce) {
    add(0);
    add(1);
    ASSERT_TRUE(queue.beginCheck());
    add(0);
    add(1);
    queue.setDictating(true);
    EXPECT_TRUE(queue.finishCheck().isEmpty());
    add(1);
    queue.setDictating(false);
    ASSERT_TRUE(queue.beginCheck());
    EXPECT_EQ(queue.finishCheck(), (QList<int>{ 0, 1 }));
}

TEST_F(FileStartQueueTest, NothingStartsWhileDictating) {
    queue.setDictating(true);
    add(0);
    add(1);
    EXPECT_FALSE(queue.beginCheck());
    queue.setDictating(false);
    ASSERT_TRUE(queue.beginCheck());
    EXPECT_EQ(queue.finishCheck(), (QList<int>{ 0, 1 }));
}

// 核对期间开始听写：留到听写结束，重新核对一次再转
TEST_F(FileStartQueueTest, DictationDuringTheCheckKeepsTheTasks) {
    add(0);
    ASSERT_TRUE(queue.beginCheck());
    queue.setDictating(true);
    add(1);
    EXPECT_TRUE(queue.finishCheck().isEmpty());
    EXPECT_FALSE(queue.beginCheck());
    queue.setDictating(false);
    ASSERT_TRUE(queue.beginCheck());
    EXPECT_EQ(queue.finishCheck(), (QList<int>{ 0, 1 }));
}

// 听写在核对回来之前就结束了：等那一次核对，不另起一次
TEST_F(FileStartQueueTest, ShortDictationDuringTheCheckDoesNotStartTwice) {
    add(0);
    ASSERT_TRUE(queue.beginCheck());
    queue.setDictating(true);
    queue.setDictating(false);
    EXPECT_FALSE(queue.beginCheck());
    EXPECT_EQ(queue.finishCheck(), QList<int>{ 0 });
}

TEST_F(FileStartQueueTest, RowsFollowTheListWhenTasksAreRemoved) {
    add(1);
    add(3);
    ASSERT_TRUE(queue.beginCheck());
    model.removeRows(0, 2);
    EXPECT_EQ(queue.finishCheck(), QList<int>{ 1 });
}

// 清空后新加的任务用户没点过转录，不能顶着原来的行号被转掉
TEST_F(FileStartQueueTest, ClearedTasksDoNotComeBackAsNewOnes) {
    add(0);
    ASSERT_TRUE(queue.beginCheck());
    model.setStringList({});
    model.setStringList({ "x", "y" });
    EXPECT_TRUE(queue.finishCheck().isEmpty());
}
