#pragma once

#include <QStringList>

// @brief 清理上次没做完就退出留下的文件：没下载完的、没解压完的，以及替换到一半的目录。
// 只能在启动时、开始任何下载之前调用
namespace Leftovers {

// roots 是程序自己下载东西的目录，不要传用户的文件夹；返回处理了几项
int clean(const QStringList& roots);

}
