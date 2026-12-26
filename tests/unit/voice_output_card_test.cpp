#include <gtest/gtest.h>

#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QThread>

#include "config/ConfigManager.h"
#include "pump_until.h"
#include "tts_voice_fixture.h"
#include "ui/controls/ModelComboBox.h"
#include "ui/controls/VoiceOutputCard.h"

using namespace TtsFixture;
using State = ModelComboBox::Badge::State;

namespace {
const QString kAmy = "vits-piper-en_US-amy-medium";
const QString kPratham = "vits-piper-hi_IN-pratham-medium";
const QString kRohan = "vits-piper-hi_IN-rohan-medium";
}

// 音色坏了之后，用户在“语音输出”卡片上看到什么、能做什么。
// 播放设备填一个不存在的：测试不出声，合成成功的标志就是“找不到输出设备”
class VoiceOutputCardTest : public ::testing::Test, protected TempVoices {
protected:
    VoiceOutputCardTest() : oldConfig(ConfigManager::configFilePath())
    {
        ConfigManager::setConfigFilePath(tmp.filePath("card.ini"));
    }
    ~VoiceOutputCardTest() override
    {
        card.reset();
        ConfigManager::setConfigFilePath(oldConfig);
    }

    // 音色先放好再建卡片，和程序启动时一样
    void showCard()
    {
        card = std::make_unique<VoiceOutputCard>();
        card->setServices(&nam, &device);
        card->setVoiceLanguage("en");
        card->setCallDevice("no such device");
        voices = card->findChild<ModelComboBox*>("tts_voice_combo");
        ASSERT_NE(voices, nullptr);
        QObject::connect(card.get(), &VoiceOutputCard::errorOccurred, card.get(),
                         [this](const QString& title, const QString& cause) { notices.append(title + '|' + cause); });
        QObject::connect(card.get(), &VoiceOutputCard::voiceStateChanged, card.get(),
                         [this](quint64, VoiceState state) { states.append(state); });
    }

    static void install(const QString& id, const QByteArray& model) { writeVoice(TtsVoiceInstaller::voiceDir(id), piperVoice(model)); }

    // 触发一件事，返回它带出来的那一条提示
    template <typename Action>
    QString noticeAfter(Action action)
    {
        const qsizetype before = notices.size();
        action();
        pumpUntil([&] { return notices.size() > before; }, 10000);
        EXPECT_EQ(notices.size(), before + 1);
        return notices.size() > before ? notices.last() : QString();
    }

    bool showsDamagedStatus() const
    {
        for (const QLabel* label : card->findChildren<QLabel*>()) {
            if (label->text().contains("files are damaged")) return true;
        }
        return false;
    }

    State badge(const QString& id) const { return voices->badgeFor(id).state; }

    QString oldConfig;
    QComboBox device;
    ModelComboBox* voices = nullptr;
    QStringList notices;
    QList<VoiceState> states;
    std::unique_ptr<VoiceOutputCard> card;
};

TEST_F(VoiceOutputCardTest, DamagedVoiceIsReportedAndCanBeDownloadedAgain)
{
    install(kAmy, "half");
    showCard();
    ASSERT_EQ(voices->currentData().toString(), kAmy);
    EXPECT_EQ(badge(kAmy), State::Installed);

    const QString damaged = noticeAfter([this] { card->speakText("hello"); });
    EXPECT_TRUE(damaged.contains(QStringLiteral("音色 Amy (US) 的文件可能已损坏"))) << damaged.toStdString();
    EXPECT_FALSE(damaged.contains(QStringLiteral("目标语言")));
    EXPECT_EQ(states.last(), VoiceState::Failed);
    EXPECT_EQ(badge(kAmy), State::Missing);
    EXPECT_TRUE(showsDamagedStatus());
    EXPECT_FALSE(card->isVoiceReady());

    // 正在下载时不拿坏文件再试一次，也不再叫人去下载
    nam.serve(kAmy, "not an archive");
    voices->requestDownload(kAmy);
    EXPECT_EQ(badge(kAmy), State::Busy);
    card->speakText("hello");
    ASSERT_EQ(notices.size(), 2);   // 立刻就有答复，不用等
    EXPECT_TRUE(notices.last().contains(QStringLiteral("音色正在下载"))) << notices.last().toStdString();
    EXPECT_TRUE(noticeAfter([] {}).startsWith(QStringLiteral("音色下载失败|")));
    ASSERT_TRUE(pumpUntil([this] { return showsDamagedStatus(); }, 1000));
    EXPECT_EQ(badge(kAmy), State::Missing);

    nam.serve(kAmy, piperVoice());
    voices->requestDownload(kAmy);
    ASSERT_TRUE(pumpUntil([this] { return badge(kAmy) == State::Installed; }, 10000));
    EXPECT_FALSE(showsDamagedStatus());
    EXPECT_TRUE(card->isVoiceReady());
    EXPECT_TRUE(noticeAfter([this] { card->speakText("hello"); }).contains(QStringLiteral("找不到输出设备")));
}

// 用户自己把好文件拷回来：再读一次能读出来，就不再显示成坏的
TEST_F(VoiceOutputCardTest, VoiceRepairedByHandIsUsableAgain)
{
    install(kAmy, "half");
    showCard();
    noticeAfter([this] { card->speakText("hello"); });
    ASSERT_EQ(badge(kAmy), State::Missing);

    install(kAmy, "good model");
    EXPECT_TRUE(noticeAfter([this] { card->speakText("hello"); }).contains(QStringLiteral("找不到输出设备")));
    EXPECT_TRUE(pumpUntil([this] { return badge(kAmy) == State::Installed; }, 5000));
    EXPECT_FALSE(showsDamagedStatus());
}

TEST_F(VoiceOutputCardTest, PreviewOfADamagedVoiceStops)
{
    install(kAmy, "bad at run");
    showCard();
    auto* preview = card->findChild<QPushButton*>();
    ASSERT_NE(preview, nullptr);
    const QString idle = preview->text();
    EXPECT_TRUE(noticeAfter([preview] { preview->click(); }).contains(QStringLiteral("可能已损坏")));
    EXPECT_EQ(preview->text(), idle);
}

// 试听途中点了停止，之后才发现音色坏了：不再弹提示
TEST_F(VoiceOutputCardTest, StoppedPreviewOnlyMarksTheVoice)
{
    install(kAmy, "half");
    showCard();
    auto* preview = card->findChild<QPushButton*>();
    preview->click();
    QThread::msleep(300);   // 不处理事件：合成线程已经报了坏，界面还没收到
    preview->click();
    ASSERT_TRUE(pumpUntil([this] { return badge(kAmy) == State::Missing; }, 5000));
    EXPECT_EQ(notices.size(), 0);
}

// 换到别的语言再换回来，默认选还能用的那个
TEST_F(VoiceOutputCardTest, DefaultVoiceIsNotADamagedOne)
{
    install(kAmy, "half");
    install("vits-piper-en_US-ryan-medium", "good model");
    showCard();
    ASSERT_EQ(voices->currentData().toString(), kAmy);
    noticeAfter([this] { card->speakText("hello"); });
    card->setVoiceLanguage("hi");
    card->setVoiceLanguage("en");
    EXPECT_EQ(voices->currentData().toString(), QString("vits-piper-en_US-ryan-medium"));
}

// 回译等场合读的是另一种语言：坏了就换同语言的下一个；下拉框里看不到坏的那个，要说明怎么找到它
TEST_F(VoiceOutputCardTest, OtherLanguageSkipsTheDamagedVoice)
{
    install(kAmy, "good model");
    install(kPratham, "half");
    install(kRohan, "half");
    showCard();
    const auto speakHindi = [this] { return noticeAfter([this] { card->speakText("namaste", "hi"); }); };

    const QString first = speakHindi();
    EXPECT_TRUE(first.contains(QStringLiteral("音色 Pratham"))) << first.toStdString();
    EXPECT_TRUE(first.contains(QStringLiteral("先把翻译的目标语言换成"))) << first.toStdString();
    EXPECT_TRUE(speakHindi().contains(QStringLiteral("音色 Rohan")));
    // 全是坏的：还说得清是哪个音色、怎么重新下载；用户自己换回好文件就能读
    EXPECT_TRUE(speakHindi().contains(QStringLiteral("音色 Pratham")));
    install(kPratham, "good model");
    EXPECT_TRUE(speakHindi().contains(QStringLiteral("找不到输出设备")));
    // 当前语言的音色没受影响
    EXPECT_EQ(badge(kAmy), State::Installed);
    EXPECT_FALSE(showsDamagedStatus());
}

// 目标语言里中文分简繁，提示要用那里真有的名字
TEST_F(VoiceOutputCardTest, ChineseVoiceNamesARealTargetLanguage)
{
    install(kAmy, "good model");
    install("vits-piper-zh_CN-huayan-medium", "half");
    showCard();
    const QString notice = noticeAfter([this] { card->speakText(QStringLiteral("你好"), "zh-Hans"); });
    EXPECT_TRUE(notice.contains("Simplified Chinese")) << notice.toStdString();   // 测试里没有装中文翻译
}

// 不是文件的问题，不能叫人去重新下载音色
TEST_F(VoiceOutputCardTest, RejectedConfigIsNotBlamedOnTheVoice)
{
    install(kAmy, "rejected");
    showCard();
    EXPECT_TRUE(noticeAfter([this] { card->speakText("hello"); }).contains(QStringLiteral("音色加载失败")));
    EXPECT_EQ(badge(kAmy), State::Installed);
}

// 用户已经停掉的那一句，发现音色坏了只标上，不弹提示
TEST_F(VoiceOutputCardTest, StoppedSentenceOnlyMarksTheVoice)
{
    install(kAmy, "half");
    showCard();
    card->speakText("hello");
    QThread::msleep(300);   // 不处理事件：合成线程已经报了坏，界面还没收到
    card->setCallDevice("another missing device");   // 换设备会停掉正在读的
    ASSERT_TRUE(pumpUntil([this] { return badge(kAmy) == State::Missing; }, 5000));
    EXPECT_EQ(notices.size(), 0);
}
