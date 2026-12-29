#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>

#include "pump_until.h"
#include "ui/pages/LiveTranscriptWidget.h"

namespace {

QString read(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

// 不断有新句子时也要每句都存：以前要等最后一句之后 2 秒，一直说话就一直不存
TEST(TranscriptAutosaveTest, EverySentenceIsOnDiskRightAway)
{
    QTemporaryDir dir;
    const QString path = dir.filePath("live.txt");
    LiveTranscriptWidget widget;
    widget.setSessionFile(path);
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 20; ++i) {
        const QString text = QString("sentence %1").arg(i);
        widget.appendUtterance(text, {}, QDateTime::currentDateTime());
        QCoreApplication::processEvents();
        EXPECT_TRUE(read(path).contains(text)) << i;
    }
    EXPECT_LT(timer.elapsed(), 1500);
    EXPECT_FALSE(widget.lastLineTime().isEmpty());
}

TEST(TranscriptAutosaveTest, FailedSaveIsToldOnceAndTriedAgain)
{
    QTemporaryDir dir;
    const QString folder = dir.filePath("transcripts");
    QFile blocker(folder);   // 该放文件夹的地方是个文件，写不进去
    ASSERT_TRUE(blocker.open(QIODevice::WriteOnly));
    blocker.close();
    LiveTranscriptWidget widget;
    int notices = 0;
    QObject::connect(&widget, &LiveTranscriptWidget::errorOccurred, [&] { ++notices; });
    widget.setSessionFile(folder + "/live.txt");
    for (int i = 0; i < 3; ++i) {
        widget.appendUtterance(QString("sentence %1").arg(i), {}, QDateTime::currentDateTime());
        QCoreApplication::processEvents();
    }
    EXPECT_EQ(notices, 1);
    ASSERT_TRUE(blocker.remove());
    widget.flushSave();   // 退出时会再调用一次
    EXPECT_TRUE(read(folder + "/live.txt").contains("sentence 2"));
}

}
