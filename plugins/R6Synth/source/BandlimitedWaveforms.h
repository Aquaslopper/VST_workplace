#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace r6
{
// Constructed once outside playback. Each octave-limited table contains only
// harmonics below the corresponding limit; JUCE's Oscillator advances phase.
class BandlimitedWaveforms
{
public:
    static constexpr int size = 2048;
    static constexpr int bands = 10; // 1 through 512 harmonics
    static constexpr int shapes = 4; // saw, pulse, square, triangle

    BandlimitedWaveforms()
    {
        constexpr double pi = std::numbers::pi_v<double>;
        for (int sample = 0; sample < size; ++sample)
        {
            const double angle = 2.0 * pi * sample / size;
            const double sine = std::sin(angle), cosine = std::cos(angle);
            double sn = 0.0, cn = 1.0;
            double saw = 0.0, pulse = 0.0, square = 0.0, triangle = 0.0;
            int band = 0;
            for (int harmonic = 1; harmonic <= 512; ++harmonic)
            {
                const double nextSin = sn * cosine + cn * sine;
                cn = cn * cosine - sn * sine;
                sn = nextSin;
                const double n = static_cast<double>(harmonic);
                saw += -2.0 / pi * sn / n;
                // Fixed 25% pulse, without the DC component.
                constexpr double sinQuarter[] { 0.0, 1.0, 0.0, -1.0 };
                constexpr double cosQuarter[] { 1.0, 0.0, -1.0, 0.0 };
                pulse += 2.0 / (pi * n) * (sinQuarter[harmonic & 3] * cn
                                             + (1.0 - cosQuarter[harmonic & 3]) * sn);
                if ((harmonic & 1) != 0)
                {
                    square += 4.0 / pi * sn / n;
                    triangle += 8.0 / (pi * pi) * (((harmonic & 3) == 1) ? 1.0 : -1.0) * sn / (n * n);
                }
                if (harmonic == (1 << band))
                {
                    const auto b = static_cast<size_t>(band++);
                    const auto i = static_cast<size_t>(sample);
                    table[0][b][i] = static_cast<float>(saw);
                    table[1][b][i] = static_cast<float>(pulse);
                    table[2][b][i] = static_cast<float>(square);
                    table[3][b][i] = static_cast<float>(triangle);
                }
            }
        }
        for (auto& shape : table)
            for (auto& band : shape) band[size] = band[0];
    }

    template <typename Sample>
    Sample sample(int shape, int band, Sample phase) const noexcept
    {
        const auto position = (phase + Sample(std::numbers::pi_v<double>))
                            * Sample(size / (2.0 * std::numbers::pi_v<double>));
        const auto index = static_cast<int>(position);
        const auto i = static_cast<size_t>(index < 0 ? 0 : (index >= size ? size - 1 : index));
        const auto fraction = std::clamp(position - Sample(i), Sample(0), Sample(1));
        const auto& values = table[static_cast<size_t>(shape)][static_cast<size_t>(band)];
        return Sample(values[i]) + fraction * Sample(values[i + 1] - values[i]);
    }

    static int bandFor(double sampleRate, double frequency) noexcept
    {
        const double allowed = sampleRate * 0.45 / frequency;
        int band = 0;
        while (band < bands - 1 && (1 << (band + 1)) <= allowed) ++band;
        return band;
    }
private:
    std::array<std::array<std::array<float, size + 1>, bands>, shapes> table {};
};
}
