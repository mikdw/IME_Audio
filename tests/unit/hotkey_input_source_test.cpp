#include <gtest/gtest.h>
#include <QtGlobal>

#ifdef Q_OS_MACOS
#include <QKeySequence>
#include <QString>

#include "qhotkey.h"
#include "qhotkey_mac_p.h"

// 启动时系统停在哪个输入法上，都不该影响全局快捷键能不能注册。
// 不切换系统输入法（那会打扰正在用电脑的人），直接拿系统装好的输入源来查。

namespace {

constexpr auto kKeys = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

struct InputSources {
    CFArrayRef list = TISCreateInputSourceList(nullptr, true);   // 含没有启用的
    ~InputSources() { if (list) CFRelease(list); }
    QList<TISInputSourceRef> all() const {
        QList<TISInputSourceRef> out;
        for (CFIndex i = 0; list && i < CFArrayGetCount(list); ++i)
            out << TISInputSourceRef(CFArrayGetValueAtIndex(list, i));
        return out;
    }
    static QString id(TISInputSourceRef s) {
        return QString::fromCFString(CFStringRef(TISGetInputSourceProperty(s, kTISPropertyInputSourceID)));
    }
    static bool hasLayout(TISInputSourceRef s) {
        return TISGetInputSourceProperty(s, kTISPropertyUnicodeKeyLayoutData) != nullptr;
    }
    TISInputSourceRef layout(const char* name) const {
        for (TISInputSourceRef s : all())
            if (hasLayout(s) && id(s) == QLatin1String("com.apple.keylayout.") + QLatin1String(name)) return s;
        return nullptr;
    }
    TISInputSourceRef inputMethod() const {
        for (TISInputSourceRef s : all())
            if (!hasLayout(s) && id(s).startsWith(QLatin1String("com.apple.inputmethod."))) return s;
        return nullptr;
    }
};

}  // namespace

// 走应用真正用的路径。英文输入法下修复前也能过，停在拼音这类输入法上时才抓得到
TEST(HotkeyInputSource, LettersAndDigitsMapUnderTheActiveInputSource) {
    const TISInputSourceRef active = TISCopyCurrentKeyboardInputSource();
    const TISInputSourceRef ascii = TISCopyCurrentASCIICapableKeyboardLayoutInputSource();
    if (!active || !ascii) GTEST_SKIP() << "no keyboard layout in this session";
    for (const char* k = kKeys; *k; ++k) {
        const QHotkey hotkey(QKeySequence(QStringLiteral("Alt+Meta+") + QLatin1Char(*k)), false);
        ASSERT_TRUE(hotkey.currentNativeShortcut().isValid()) << *k;
        // 停在输入法上时，要和停在用户的英文布局上得到同一个键
        quint32 expected = 0;
        ASSERT_TRUE(qhotkeyMacKeycode(*k, { InputSources::hasLayout(active) ? active : ascii, ascii }, expected)) << *k;
        EXPECT_EQ(hotkey.currentNativeShortcut().key, expected) << *k;
    }
    CFRelease(active);
    CFRelease(ascii);
}

TEST(HotkeyInputSource, InputMethodIsSkippedInFavourOfTheEnglishLayout) {
    const InputSources sources;
    const TISInputSourceRef ime = sources.inputMethod();
    const TISInputSourceRef us = sources.layout("US");
    if (!ime || !us) GTEST_SKIP() << "no input method or US layout installed";
    quint32 code = 999;
    EXPECT_FALSE(qhotkeyMacKeycode('Y', { ime }, code));
    EXPECT_FALSE(qhotkeyMacKeycode('Y', { nullptr }, code));
    EXPECT_EQ(code, 999u);
    ASSERT_TRUE(qhotkeyMacKeycode('Y', { nullptr, ime, us }, code));
    EXPECT_EQ(code, quint32(kVK_ANSI_Y));
    // 英文布局的数字在主键盘区，不是小键盘
    ASSERT_TRUE(qhotkeyMacKeycode('1', { ime, us }, code));
    EXPECT_EQ(code, quint32(kVK_ANSI_1));
}

// 法语键盘上 A 在美式键盘 Q 的位置：要按用户正在用的布局，不能一律按英文布局
TEST(HotkeyInputSource, LayoutInUseWinsOverTheFallback) {
    const InputSources sources;
    const TISInputSourceRef french = sources.layout("French");
    const TISInputSourceRef us = sources.layout("US");
    if (!french || !us) GTEST_SKIP() << "French or US layout not installed";
    quint32 code = 0;
    ASSERT_TRUE(qhotkeyMacKeycode('A', { french, us }, code));
    EXPECT_EQ(code, quint32(kVK_ANSI_Q));
    ASSERT_TRUE(qhotkeyMacKeycode('A', { us, french }, code));
    EXPECT_EQ(code, quint32(kVK_ANSI_A));
}

// 个别布局（如 Ukrainian-QWERTY）自己打不出英文字母，靠排在后面的英文布局补上
TEST(HotkeyInputSource, EveryInstalledLayoutResolvesWithTheFallback) {
    const InputSources sources;
    const TISInputSourceRef us = sources.layout("US");
    if (!us) GTEST_SKIP() << "US layout not installed";
    for (TISInputSourceRef s : sources.all()) {
        if (!InputSources::hasLayout(s)) continue;
        for (const char* k = kKeys; *k; ++k) {
            quint32 code = 0;
            EXPECT_TRUE(qhotkeyMacKeycode(*k, { s, us }, code)) << InputSources::id(s).toStdString() << " " << *k;
        }
    }
}
#endif
