#pragma once
#include <QByteArray>
#include <algorithm>
#include <cmath>
#include <vector>

// 测试用的录音：16 kHz 单声道

constexpr int kRate = 16000;

inline QByteArray audio(double seconds, char fill = 1)
{
    return QByteArray(qsizetype(seconds * kRate) * 2, fill);
}

// 合成元音：周期脉冲过三个共振峰，每隔一阵换一个元音
inline QByteArray voice(double seconds)
{
    const int n = int(seconds * kRate);
    std::vector<double> x(size_t(n), 0.0);
    double phase = 0;
    for (int i = 0; i < n; ++i) {
        const double t = double(i) / kRate;
        phase += (130 + 25 * std::sin(2 * M_PI * 1.7 * t)) / kRate;
        if (phase >= 1) { phase -= 1; x[size_t(i)] = 1; }
    }
    const double vowels[][3] = { { 730, 1090, 2440 }, { 270, 2290, 3010 }, { 570, 840, 2410 }, { 530, 1840, 2480 } };
    for (int k = 0; k < 3; ++k) {
        const double r = std::exp(-M_PI * (80 + 30 * k) / kRate);
        double y1 = 0, y2 = 0, f = vowels[0][k];
        for (int i = 0; i < n; ++i) {
            f += (vowels[(i / (kRate / 5)) % 4][k] - f) * 0.002;
            const double y = x[size_t(i)] + 2 * r * std::cos(2 * M_PI * f / kRate) * y1 - r * r * y2;
            y2 = y1;
            y1 = x[size_t(i)] = y;
        }
    }
    double peak = 1e-9;
    for (double v : x) peak = std::max(peak, std::abs(v));
    QByteArray pcm(n * 2, 0);
    auto* out = reinterpret_cast<int16_t*>(pcm.data());
    for (int i = 0; i < n; ++i) {
        const double syllable = 0.55 + 0.45 * std::sin(2 * M_PI * 4 * i / kRate);
        out[i] = int16_t(x[size_t(i)] / peak * syllable * 12000);
    }
    return pcm;
}
