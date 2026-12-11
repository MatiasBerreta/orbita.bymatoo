#pragma once

// FFT compleja radix-2 iterativa (sin dependencias). Tablas reservadas en prepare().

#include <cmath>
#include <complex>
#include <vector>

namespace orbita
{
class Fft
{
public:
    void prepare (int size)
    {
        n = size;
        log2n = 0;
        while ((1 << log2n) < n) ++log2n;
        rev.resize ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            int r = 0;
            for (int b = 0; b < log2n; ++b)
                if (i & (1 << b)) r |= 1 << (log2n - 1 - b);
            rev[(size_t) i] = r;
        }
        tw.resize ((size_t) n / 2);
        const double pi = 3.14159265358979323846;
        for (int i = 0; i < n / 2; ++i)
            tw[(size_t) i] = std::polar (1.0f, (float) (-2.0 * pi * i / n));
    }

    int size() const { return n; }

    // en el lugar; inverse=true no divide por n
    void transform (std::complex<float>* x, bool inverse) const
    {
        for (int i = 0; i < n; ++i)
            if (i < rev[(size_t) i]) std::swap (x[i], x[rev[(size_t) i]]);

        for (int len = 2; len <= n; len <<= 1)
        {
            const int half = len / 2, step = n / len;
            for (int i = 0; i < n; i += len)
                for (int j = 0; j < half; ++j)
                {
                    auto w = tw[(size_t) (j * step)];
                    if (inverse) w = std::conj (w);
                    const auto u = x[i + j];
                    const auto v = x[i + j + half] * w;
                    x[i + j] = u + v;
                    x[i + j + half] = u - v;
                }
        }
    }

private:
    int n = 0, log2n = 0;
    std::vector<int> rev;
    std::vector<std::complex<float>> tw;
};
} // namespace orbita
