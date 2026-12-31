#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <vector>

// Detector de tonalidad: cromagrama + perfiles Krumhansl-Schmuckler.
// Claves 0-11 = mayor (C..B), 12-23 = menor.
class KeyDetector
{
public:
    static constexpr int N = 8192, Hop = 4096;
    std::array<std::atomic<int>, 4> ranked;
    std::array<std::atomic<float>, 12> chromaOut;
    std::atomic<float> refHz { 440.0f };
    std::atomic<bool> resetRequest { false };

    KeyDetector() : ring (N), buf (N) { clear(); }

    void prepare (double sampleRate)
    {
        dec = std::max (1, (int) std::lround (sampleRate / 11025.0));
        fs = sampleRate / dec;
        const double w = 2.0 * pi * std::min (4000.0, sampleRate * 0.4) / sampleRate;
        const double alpha = std::sin (w) / (2.0 * 0.7071), c = std::cos (w), a0 = 1 + alpha;
        b0 = (1 - c) / 2 / a0; b1 = (1 - c) / a0; a1 = -2 * c / a0; a2 = (1 - alpha) / a0;
        z = {};
        pos = filled = count = 0;
    }

    void push (float x)
    {
        if (resetRequest.exchange (false)) clear();
        double y = x;
        for (int s = 0; s < 2; ++s)   // dos pasabajos antes de diezmar
        {
            const double out = b0 * y + z[s][0];
            z[s][0] = b1 * y - a1 * out + z[s][1];
            z[s][1] = b0 * y - a2 * out;
            y = out;
        }
        if (++count < dec) return;
        count = 0;
        ring[pos] = (float) y;
        pos = (pos + 1) % N;
        if (++filled >= N) { analyse(); filled = N - Hop; }
    }

private:
    static constexpr double pi = 3.14159265358979323846;

    void clear()
    {
        total = {};
        tuning = {};
        for (auto& r : ranked) r = -1;
        for (auto& v : chromaOut) v = 0.0f;
        refHz = 440.0f;
        filled = 0;
    }

    void fft()
    {
        for (int i = 1, j = 0; i < N; ++i)
        {
            int bit = N >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap (buf[i], buf[j]);
        }
        for (int len = 2; len <= N; len <<= 1)
        {
            const auto step = std::polar (1.0, -2.0 * pi / len);
            for (int i = 0; i < N; i += len)
            {
                std::complex<double> w (1.0, 0.0);
                for (int k = 0; k < len / 2; ++k, w *= step)
                {
                    const auto u = buf[i + k], v = buf[i + k + len / 2] * w;
                    buf[i + k] = u + v;
                    buf[i + k + len / 2] = u - v;
                }
            }
        }
    }

    void analyse()
    {
        double energy = 0;
        for (int i = 0; i < N; ++i)
        {
            const double s = ring[(pos + i) % N];
            energy += s * s;
            buf[i] = s * (0.5 - 0.5 * std::cos (2.0 * pi * i / (N - 1)));
        }
        if (std::sqrt (energy / N) < 0.003) return;   // silencio
        fft();

        double top = 0;
        for (int i = 1; i < N / 2; ++i) top = std::max (top, std::abs (buf[i]));

        std::array<double, 12> frame {};
        const double offset = std::arg (tuning) / (2.0 * pi);
        for (int i = 2; i < N / 2 - 1; ++i)
        {
            const double m = std::abs (buf[i]), l = std::abs (buf[i - 1]), r = std::abs (buf[i + 1]);
            if (m < top * 0.02 || m <= l || m < r) continue;
            const double d = 0.5 * (l - r) / (l - 2 * m + r - 1e-12);
            const double f = (i + d) * fs / N;
            if (f < 55.0 || f > 2000.0) continue;
            const double midi = 69.0 + 12.0 * std::log2 (f / 440.0);
            const double weight = std::sqrt (m / top);
            tuning += std::polar (weight, 2.0 * pi * (midi - std::round (midi)));
            const int note = (int) std::lround (midi - offset);
            frame[((note % 12) + 12) % 12] += weight;
        }
        double sum = 0;
        for (double v : frame) sum += v;
        if (sum <= 0) return;
        for (int i = 0; i < 12; ++i) total[i] += frame[i] / sum;
        refHz = (float) (440.0 * std::pow (2.0, std::arg (tuning) / (2.0 * pi) / 12.0));
        rank();
    }

    void rank()
    {
        static const double maj[12] = { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
        static const double min[12] = { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };
        double mean = 0, peak = 0;
        for (double v : total) { mean += v / 12.0; peak = std::max (peak, v); }
        std::array<std::pair<double, int>, 24> score;
        for (int k = 0; k < 24; ++k)
        {
            const double* p = k < 12 ? maj : min;
            double pm = 0, num = 0, da = 0, db = 0;
            for (int i = 0; i < 12; ++i) pm += p[i] / 12.0;
            for (int i = 0; i < 12; ++i)
            {
                const double a = total[(i + k % 12) % 12] - mean, b = p[i] - pm;
                num += a * b; da += a * a; db += b * b;
            }
            score[k] = { num / std::sqrt (da * db + 1e-12), k };
        }
        std::sort (score.rbegin(), score.rend());
        for (int i = 0; i < 4; ++i) ranked[i] = score[i].second;
        for (int i = 0; i < 12; ++i) chromaOut[i] = (float) (total[i] / peak);
    }

    std::vector<float> ring;
    std::vector<std::complex<double>> buf;
    std::array<double, 12> total {};
    std::complex<double> tuning {};
    std::array<std::array<double, 2>, 2> z {};
    double fs = 11025, b0 = 1, b1 = 0, a1 = 0, a2 = 0;
    int dec = 4, pos = 0, filled = 0, count = 0;
};
