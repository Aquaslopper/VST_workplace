#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace undertow
{

// Values outside +-100 (and NaN) are flushed to zero. Plain comparisons only,
// so the check survives /fp:fast.
inline double flushRunaway (double value) noexcept
{
    return (value >= -100.0 && value <= 100.0) ? value : 0.0;
}

// One-pole exponential smoother in physical units.
struct Smoother
{
    double current = 0.0;
    double target = 0.0;
    double coefficient = 1.0;

    void setTime (double sampleRate, double seconds) noexcept
    {
        coefficient = 1.0 - std::exp (-1.0 / (seconds * sampleRate));
    }

    void snap() noexcept { current = target; }

    double next() noexcept
    {
        current += coefficient * (target - current);
        return current;
    }
};

// Four-line feedback delay network. Each line's read head is a two-grain
// pitch-lowering shifter, so every trip around the loop lowers that line by
// its share of the Sink rate. The falling tail drops under the in-loop DC
// blocker and leaves the loop instead of ringing as a low rumble.
class Engine
{
public:
    static constexpr int numLines = 4;
    static constexpr double pi = 3.14159265358979323846;

    // Line lengths at Size 0 (x0.25) and Size 1 (x2) are these times the scale.
    static constexpr std::array<double, numLines> baseLineMs { 23.3, 31.9, 37.7, 47.1 };
    // Each line sinks at its own share of the Sink rate, so the four lines
    // fall at different speeds and the tail stacks into a chord.
    static constexpr std::array<double, numLines> sinkShare { 1.0, 0.5, 0.75, 1.25 };

    static constexpr double grainMs = 50.0;
    static constexpr double maxSinkRate = 24.0;
    static constexpr double dcBlockHz = 20.0;
    static constexpr double maxDampFraction = 0.45;
    static constexpr double maxFeedback = 0.995;
    // Linear fractional-delay reads lose high-frequency energy each pass; the measured
    // 60 dB fall time runs about 20% short without this (tests.cpp, decay test).
    static constexpr double decayCalibration = 0.8;
    static constexpr double loopCeiling = 0.5;
    static constexpr double injectGain = 0.5;
    static constexpr double wetGain = 2.0;
    static constexpr double smoothingSeconds = 0.05;

    void prepare (double newSampleRate)
    {
        sampleRate = newSampleRate;

        const auto minimumCapacity = static_cast<std::size_t> (0.25 * sampleRate) + 64;
        capacity = 1;
        while (capacity < minimumCapacity)
            capacity <<= 1;
        mask = capacity - 1;

        for (auto& line : lines)
            line.buffer.assign (capacity, 0.0f);

        grainLength = grainMs * 0.001 * sampleRate;
        dcCoefficient = std::exp (-2.0 * pi * dcBlockHz / sampleRate);

        for (auto& smoother : lineSmoothers)
            smoother.setTime (sampleRate, smoothingSeconds);
        for (auto& smoother : growthSmoothers)
            smoother.setTime (sampleRate, smoothingSeconds);
        feedbackSmoother.setTime (sampleRate, smoothingSeconds);
        dampSmoother.setTime (sampleRate, smoothingSeconds);
        mixSmoother.setTime (sampleRate, smoothingSeconds);

        reset();
    }

    void reset()
    {
        for (auto& line : lines)
        {
            std::fill (line.buffer.begin(), line.buffer.end(), 0.0f);
            line.dcInput = 0.0;
            line.dcOutput = 0.0;
            line.dampState = 0.0;
        }

        grainPhase = 0.0;
        writePosition = 0;
    }

    // size01: 0..1, decaySeconds: time to fall 60 dB, sinkRate: semitones per second
    // the tail falls, dampHz: loop lowpass cutoff, mix01: 0..1 wet amount.
    void setParameters (double size01, double decaySeconds, double sinkRate, double dampHz, double mix01)
    {
        const double size = std::clamp (size01, 0.0, 1.0);
        const double scale = 0.25 * std::pow (8.0, size);
        const double rate = std::clamp (sinkRate, 0.0, maxSinkRate);

        double meanLoopSeconds = 0.0;
        for (int line = 0; line < numLines; ++line)
        {
            const double lineSeconds = baseLineMs[static_cast<std::size_t> (line)] * 0.001 * scale;
            // Semitones per pass, so the glide is the same rate whatever the line length.
            const double semitonesPerPass = rate * sinkShare[static_cast<std::size_t> (line)] * lineSeconds;
            const double growth = 1.0 - std::exp2 (-semitonesPerPass / 12.0);

            lineSmoothers[static_cast<std::size_t> (line)].target = lineSeconds * sampleRate;
            growthSmoothers[static_cast<std::size_t> (line)].target = growth;

            // The sink adds on average half a grain of read lag per pass.
            meanLoopSeconds += lineSeconds + growth * grainMs * 0.001 * 0.5;
        }
        meanLoopSeconds /= numLines;

        // Per-pass gain so a loop of meanLoopSeconds loses 60 dB in decaySeconds.
        const double feedback = std::pow (10.0, -3.0 * decayCalibration * meanLoopSeconds / std::max (decaySeconds, 0.05));
        feedbackSmoother.target = std::min (feedback, maxFeedback);

        const double cutoff = std::clamp (dampHz, 20.0, maxDampFraction * sampleRate);
        dampSmoother.target = 1.0 - std::exp (-2.0 * pi * cutoff / sampleRate);

        mixSmoother.target = std::clamp (mix01, 0.0, 1.0);
    }

    // Jump smoothed controls to their targets, e.g. after loading state.
    void snapControls()
    {
        for (auto& smoother : lineSmoothers)
            smoother.snap();
        for (auto& smoother : growthSmoothers)
            smoother.snap();
        feedbackSmoother.snap();
        dampSmoother.snap();
        mixSmoother.snap();
    }

    template <typename Sample>
    void process (Sample* left, Sample* right, int numSamples)
    {
        for (int sample = 0; sample < numSamples; ++sample)
        {
            const double dryLeft = flushRunaway (static_cast<double> (left[sample]));
            const double dryRight = flushRunaway (static_cast<double> (right[sample]));
            const double injectLeft = dryLeft * injectGain;
            const double injectRight = dryRight * injectGain;

            // Grain A has window sin^2; grain B sits half a grain later with window cos^2.
            const double sineA = std::sin (pi * grainPhase / grainLength);
            const double windowA = sineA * sineA;
            double phaseB = grainPhase + 0.5 * grainLength;
            if (phaseB >= grainLength)
                phaseB -= grainLength;

            const double damp = dampSmoother.next();
            std::array<double, numLines> mixedInput {};
            for (int line = 0; line < numLines; ++line)
            {
                auto& state = lines[static_cast<std::size_t> (line)];
                const double lineSamples = lineSmoothers[static_cast<std::size_t> (line)].next();
                const double growth = growthSmoothers[static_cast<std::size_t> (line)].next();

                const double shifted = windowA * readLine (state, lineSamples + growth * grainPhase)
                                     + (1.0 - windowA) * readLine (state, lineSamples + growth * phaseB);

                // In-loop DC blocker: first-order highpass at dcBlockHz.
                const double blocked = flushRunaway (shifted - state.dcInput + dcCoefficient * state.dcOutput);
                state.dcInput = flushRunaway (shifted);
                state.dcOutput = blocked;

                state.dampState = flushRunaway (state.dampState + damp * (blocked - state.dampState));
                mixedInput[static_cast<std::size_t> (line)] = state.dampState;
            }

            const double feedback = feedbackSmoother.next();
            const double mix = mixSmoother.next();

            // Orthonormal 4x4 Hadamard mixing matrix (scaled by 1/2).
            const double e0 = mixedInput[0];
            const double e1 = mixedInput[1];
            const double e2 = mixedInput[2];
            const double e3 = mixedInput[3];
            const std::array<double, numLines> mixed {
                0.5 * (e0 + e1 + e2 + e3),
                0.5 * (e0 - e1 + e2 - e3),
                0.5 * (e0 + e1 - e2 - e3),
                0.5 * (e0 - e1 - e2 + e3),
            };

            for (int line = 0; line < numLines; ++line)
            {
                const double product = feedback * mixed[static_cast<std::size_t> (line)];
                const double loopOut = loopCeiling * std::tanh (product / loopCeiling);
                const double injected = (line % 2 == 0) ? injectLeft : injectRight;
                auto& state = lines[static_cast<std::size_t> (line)];
                state.buffer[writePosition] = static_cast<float> (injected + loopOut);
            }

            const double wetLeft = wetGain * 0.5 * (mixed[0] + mixed[2]);
            const double wetRight = wetGain * 0.5 * (mixed[1] + mixed[3]);
            left[sample] = static_cast<Sample> ((1.0 - mix) * dryLeft + mix * wetLeft);
            right[sample] = static_cast<Sample> ((1.0 - mix) * dryRight + mix * wetRight);

            writePosition = (writePosition + 1) & mask;
            grainPhase += 1.0;
            if (grainPhase >= grainLength)
                grainPhase -= grainLength;
        }
    }

private:
    struct Line
    {
        std::vector<float> buffer;
        double dcInput = 0.0;
        double dcOutput = 0.0;
        double dampState = 0.0;
    };

    // Linear-interpolated read `delay` samples behind the write head.
    double readLine (const Line& line, double delay) const noexcept
    {
        const double position = static_cast<double> (writePosition) + static_cast<double> (capacity) - delay;
        const auto base = static_cast<std::size_t> (position);
        const double fraction = position - static_cast<double> (base);
        const double first = line.buffer[base & mask];
        const double second = line.buffer[(base + 1) & mask];
        return first + fraction * (second - first);
    }

    double sampleRate = 44100.0;
    std::size_t capacity = 1;
    std::size_t mask = 0;
    std::size_t writePosition = 0;
    double grainLength = 1.0;
    double grainPhase = 0.0;
    double dcCoefficient = 0.0;

    std::array<Line, numLines> lines;
    std::array<Smoother, numLines> lineSmoothers;
    std::array<Smoother, numLines> growthSmoothers;
    Smoother feedbackSmoother;
    Smoother dampSmoother;
    Smoother mixSmoother;
};

} // namespace undertow
