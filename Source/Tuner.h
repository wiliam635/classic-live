#pragma once
// Detecção de altura para o afinador (autocorrelação normalizada).
#include <cmath>
#include <vector>

namespace cl
{
// Devolve a frequência em Hz, ou 0 se não houver nota clara.
inline double detectPitch (const std::vector<float>& x, double sampleRate)
{
    const int size = (int) x.size();
    const int minLag = (int) (sampleRate / 1500.0);
    const int maxLag = std::min (size / 2, (int) (sampleRate / 27.0));
    double energy = 0;
    for (float v : x) energy += (double) v * v;
    if (size < 512 || std::sqrt (energy / size) < 0.003) return 0.0;

    std::vector<double> score ((size_t) maxLag + 1, 0.0);
    for (int lag = 1; lag <= maxLag; ++lag)
    {
        double ac = 0, norm = 0;
        for (int i = 0; i + lag < size; ++i)
        {
            ac += (double) x[(size_t) i] * x[(size_t) (i + lag)];
            norm += (double) x[(size_t) i] * x[(size_t) i] + (double) x[(size_t) (i + lag)] * x[(size_t) (i + lag)];
        }
        score[(size_t) lag] = norm > 0 ? 2.0 * ac / norm : 0.0;
    }

    int start = 1;
    while (start < maxLag && score[(size_t) start] > 0) ++start;     // pula o pico em zero
    double best = 0;
    for (int lag = start; lag < maxLag; ++lag)
        best = std::max (best, score[(size_t) lag]);
    if (best < 0.6) return 0.0;

    for (int lag = std::max (start, minLag); lag < maxLag; ++lag)
    {
        const double a = score[(size_t) lag - 1], b = score[(size_t) lag], c = score[(size_t) lag + 1];
        if (b >= 0.9 * best && b >= a && b >= c)
        {
            const double d = a - 2 * b + c;
            const double offset = d != 0 ? 0.5 * (a - c) / d : 0.0;
            return sampleRate / (lag + offset);
        }
    }
    return 0.0;
}
} // namespace cl
