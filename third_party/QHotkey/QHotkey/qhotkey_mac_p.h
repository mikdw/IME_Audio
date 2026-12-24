#ifndef QHOTKEY_MAC_P_H
#define QHOTKEY_MAC_P_H

#include <QList>
#include <Carbon/Carbon.h>

// 按顺序在各个输入源的键盘布局里找能打出 ch 的按键；输入法本身没有布局数据，跳过
bool qhotkeyMacKeycode(UTF16Char ch, const QList<TISInputSourceRef> &sources, quint32 &keycode);

#endif // QHOTKEY_MAC_P_H
