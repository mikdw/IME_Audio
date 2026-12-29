#include <gtest/gtest.h>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include "utils/CrashHistory.h"

namespace {

using Crash = CrashHistory::Crash;

class CrashHistoryTest : public ::testing::Test {
protected:
    void write(const QString& path, const QByteArray& bytes, const QDateTime& time = {})
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write(bytes);
        f.flush();
        if (time.isValid()) ASSERT_TRUE(f.setFileTime(time, QFileDevice::FileModificationTime));
    }
    QTemporaryDir dir;
    CrashHistory history{ dir.path() };
    QDateTime now = QDateTime::fromSecsSinceEpoch(1800000000);
};

TEST_F(CrashHistoryTest, ReopensAtMostThreeTimesInTenMinutes)
{
    EXPECT_TRUE(history.add({ now }));
    EXPECT_TRUE(history.add({ now.addSecs(10) }));
    EXPECT_TRUE(history.add({ now.addSecs(20) }));
    EXPECT_FALSE(history.add({ now.addSecs(30) }));
    EXPECT_FALSE(history.add({ now.addSecs(599) }));
    EXPECT_TRUE(history.add({ now.addSecs(600) }));      // 第一次已经过了 10 分钟；没重开的不占次数
    EXPECT_FALSE(history.add({ now.addSecs(601) }));
}

TEST_F(CrashHistoryTest, ClockSetBackDoesNotBlockReopening)
{
    for (int i = 0; i < 3; ++i) history.add({ now });
    EXPECT_TRUE(history.add({ now.addDays(-1) }));
}

TEST_F(CrashHistoryTest, CannotCountMeansNoReopening)
{
    write(dir.filePath("crashes"), "a file is in the way");
    EXPECT_FALSE(history.add({ now }));
}

TEST_F(CrashHistoryTest, LastCrashIsReportedOnce)
{
    EXPECT_FALSE(history.takeUnreported());
    history.add({ now, CrashHistory::Idle });
    history.add({ now.addSecs(5), CrashHistory::Dictating | CrashHistory::Listening });
    const auto crash = history.takeUnreported();
    ASSERT_TRUE(crash);
    EXPECT_EQ(crash->time, now.addSecs(5));
    EXPECT_EQ(crash->activity, 3);
    EXPECT_FALSE(history.takeUnreported());
}

TEST_F(CrashHistoryTest, DamagedNoteIsIgnored)
{
    write(history.dir() + "/unreported", "garbage");
    EXPECT_FALSE(history.takeUnreported());
}

TEST_F(CrashHistoryTest, KeepsTheReportOfThisCrashOnly)
{
    const QString reports = dir.filePath("reports");
    write(reports + "/ImeAudio-old.ips", "old", now.addSecs(-3600));
    write(reports + "/ime_engine-now.ips", "engine", now.addSecs(2));
    EXPECT_FALSE(history.saveReport({ now }, reports, "ImeAudio"));
    EXPECT_FALSE(history.hasRecords());
    write(reports + "/ImeAudio-now.ips", "now", now.addSecs(3));
    EXPECT_TRUE(history.saveReport({ now }, reports, "ImeAudio"));
    EXPECT_TRUE(history.hasRecords());
    const QString record = history.dir() + '/' + now.toString("yyyyMMdd_HHmmss");
    EXPECT_EQ(QDir(record).entryList(QDir::Files), QStringList{ "ImeAudio-now.ips" });
}

TEST_F(CrashHistoryTest, KeepsTheEndOfTheLogAndTheLastTenCrashes)
{
    const QString log = dir.filePath("app.log");
    write(log, QByteArray(400 * 1024, 'a') + "THE END");
    for (int i = 0; i < 12; ++i) EXPECT_TRUE(history.saveLog({ now.addSecs(i * 60) }, log));
    const QStringList records = QDir(history.dir()).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    ASSERT_EQ(records.size(), CrashHistory::kMaxRecords);
    EXPECT_EQ(records.first(), now.addSecs(120).toString("yyyyMMdd_HHmmss"));
    QFile saved(history.dir() + '/' + records.last() + "/voice_ime.log");
    ASSERT_TRUE(saved.open(QIODevice::ReadOnly));
    const QByteArray text = saved.readAll();
    EXPECT_EQ(text.size(), 300 * 1024);
    EXPECT_TRUE(text.endsWith("THE END"));
}

}
