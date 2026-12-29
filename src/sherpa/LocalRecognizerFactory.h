#pragma once

class LocalRecognizer;
class QObject;

// 本地识别放在哪里跑由平台决定，实现在 src/platform/<平台>/LocalRecognizer_*
LocalRecognizer* createLocalRecognizer(QObject* parent);
