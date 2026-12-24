#pragma once
#include <gtest/gtest.h>
#include <QApplication>
#include <QFile>
#include <QFontMetrics>

#include "ui/controls/UiFont.h"

// 字号测试共用的夹具：两个测试文件属于同一个 UiFontTest 套件，夹具必须是同一个类型
namespace uifont_test {

inline QString readTheme(const char* name)
{
    QFile file(QStringLiteral(IME_AUDIO_RESOURCES_DIR "/style/") + QLatin1String(name));
    EXPECT_TRUE(file.open(QFile::ReadOnly)) << name;
    return QString::fromUtf8(file.readAll());
}

// 版面按"默认字号 = 12 像素文字"设计；直接用像素字号量，结果与测试平台的 DPI 无关
inline QFontMetrics metricsAtCurrentSize(bool bold = false)
{
    QFont font = QApplication::font();
    font.setPixelSize(qRound(12 * UiFont::scale()));
    font.setBold(bold);
    return QFontMetrics(font);
}

// 测试会改全局的字号、应用字体和样式表，结束时必须原样还回去，否则影响同一进程里的其它测试
class UiFontTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        oldStyleSheet = qApp->styleSheet();
        oldFont = QApplication::font();
        UiFont::setCurrent(QString(), kUiFontBaseSize);
    }
    void TearDown() override
    {
        UiFont::setCurrent(QString(), kUiFontBaseSize);
        qApp->setStyleSheet(oldStyleSheet);
        UiFont::refresh();
        QApplication::setFont(oldFont);
    }
    // 和 MainWin 的应用顺序一致：先样式表，再 refresh
    static void apply(const QString& family, int size, const char* theme = "myblackstyle.qss")
    {
        UiFont::setCurrent(family, size);
        qApp->setStyleSheet(UiFont::styleSheet(readTheme(theme)));
        UiFont::refresh();
    }
    QString oldStyleSheet;
    QFont oldFont;
};

}  // namespace uifont_test
