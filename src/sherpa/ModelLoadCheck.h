#pragma once
#include <QString>
#include <exception>
#include <memory>
#include <type_traits>
#include <variant>

// @brief 加载识别、标点模型的几个判断：文件有没有坏、装上的识别器能不能用、不能用时怎么告诉用户。不依赖 sherpa，便于单测
namespace ModelLoadCheck {

// 返回第一个明显坏掉的文件（空文件、残缺的分词器 JSON），没有则为空。必须在交给 sherpa 之前查：
// 分词器 JSON 解析不了时它直接退出整个程序，tokens.txt 是空的则照样加载成功、识别恒为空
QString damagedFile(const QString& modelDir);

// 缺模型文件或 tokens.txt 时 sherpa 不抛异常，给的是一个空壳（Get() 为空），拿去识别永远得到空文字
template <typename... Recognizers>
bool usable(const std::variant<std::monostate, std::unique_ptr<Recognizers>...>& recognizer)
{
    return std::visit([](const auto& r) {
        if constexpr (std::is_same_v<std::decay_t<decltype(r)>, std::monostate>) return false;
        else return r && r->Get();
    }, recognizer);
}

// 调用 sherpa 的 C 接口：里面抛出异常时返回空，原因写进 error。
// 不能直接写 try { function(...) }：MSVC 按默认的 /EHsc 编译时认定 extern "C" 函数不抛异常，Release 版里那个 catch 不生效，
// 程序照样中止。经 volatile 函数指针调用，编译器认不出调的是谁，三个平台都接得住
template <typename R, typename... Params, typename... Args>
R* callGuarded(QString& error, R* (*function)(Params...), Args... args)
{
    R* (*volatile call)(Params...) = function;
    try {
        return call(args...);
    } catch (const std::exception& e) {
        error = QString::fromLocal8Bit(e.what());
    } catch (...) {
        error = QStringLiteral("unknown error");
    }
    return nullptr;
}

struct Notice {
    QString title;
    QString cause;
};

// language、model 是设置页上看到的名字：卸载重下要先在那里找到这个模型
inline Notice failureNotice(bool cudaFailed, const QString& language, const QString& model)
{
    if (cudaFailed)
        return { QStringLiteral("GPU 加速初始化失败"),
                 QStringLiteral("该模型需要显卡运行，但 CUDA 初始化失败，请检查显卡驱动与 CUDA 组件，或切换到 CPU 模式") };
    return { QStringLiteral("识别模型加载失败"),
             QStringLiteral("模型文件可能已损坏或不完整。请到“转录设置”页，把识别语言选为“%1”，在模型列表里卸载 %2，再点它重新下载")
                 .arg(language, model) };
}

// 没下载和正在下载用同一句：没装好的目录可能正在下载，也可能是上次没下完留下的
inline Notice notInstalledNotice(const QString& language, const QString& model)
{
    return { QStringLiteral("识别模型还没下载好"),
             QStringLiteral("“%1”选的 %2 还没有下载好。请到“转录设置”页点它下载（正在下载的等它下完），或改选已下载的模型，再重新开始转录")
                 .arg(language, model) };
}

// 标点模型不在模型列表里，点识别模型时顺带下载
inline Notice punctFailureNotice()
{
    return { QStringLiteral("标点模型加载失败"),
             QStringLiteral("模型文件可能已损坏。识别不受影响，只是标点会变差。请到“转录设置”页，"
                            "在模型列表里点一下正在用的模型，会重新下载标点模型（约 280 MB）") };
}

// 点了一个识别模型，要不要下载标点模型。坏了的一定重下，不管点的模型用不用它：
// 用到它的可能是听对方说话那条通道，不能为了重下就让用户改自己的识别语言
inline bool punctNeedsDownload(bool usedByModel, bool installed, bool broken, bool installing)
{
    return !installing && (broken || (usedByModel && !installed));
}

}
