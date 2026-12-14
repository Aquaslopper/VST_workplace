// VERBATIM PluginProcessor.cpp lines 201-340
namespace
{
struct Coefficients
{
    float b0, b1, b2, a1, a2;

    // First-order allpass frequency substitution. Keep the stored coefficients
    // verbatim at the reference rate and zero frequency offset.
    Coefficients shifted(float octaves, float overallscale) const noexcept
    {
        if (octaves == 0 && overallscale == 1) return *this;
        const double ratio = std::exp2(static_cast<double>(octaves)) / overallscale;
        const double k = (ratio - 1) / (ratio + 1);
        const double norm = 1 + a1*k + a2*k*k;
        return { float((b0 + b1*k + b2*k*k) / norm),
                 float((2*k*(b0 + b2) + b1*(1 + k*k)) / norm),
                 float((b0*k*k + b1*k + b2) / norm),
                 float((2*k*(1 + a2) + a1*(1 + k*k)) / norm),
                 float((k*k + a1*k + a2) / norm) };
    }

    Coefficients towards(const Coefficients& other, float t) const noexcept
    {
        return { b0 + t*(other.b0-b0), b1 + t*(other.b1-b1), b2 + t*(other.b2-b2),
                 a1 + t*(other.a1-a1), a2 + t*(other.a2-a2) };
    }
};
constexpr Coefficients shelf { 1.00826505f, -1.97860751f, 0.97104258f, -1.97884687f, 0.97906827f };
constexpr Coefficients hp { 0.9800525f, -1.9601050f, 0.9800525f, -1.9597070f, 0.9605029f };
constexpr Coefficients lp { 0.0831599f, 0.1663197f, 0.0831599f, -1.0351712f, 0.3678107f };

struct BiquadState
{
    float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    float run(float x, const Coefficients& c) noexcept
    {
        const float y = c.b0*x + c.b1*x1 + c.b2*x2 - c.a1*y1 - c.a2*y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        return y;
    }
};

struct Delay
{
    std::vector<float> data;
    int index = 0;
    void prepare(int n) { data.resize(static_cast<size_t>(n)); }
    void clear() noexcept { std::fill(data.begin(), data.end(), 0.0f); index = 0; }
    float tap(float delay) const noexcept
    {
        const int capacity = static_cast<int>(data.size());
        float position = static_cast<float>(index) - juce::jlimit(1.0f, float(capacity - 1), delay);
        if (position < 0) position += float(capacity);
        const int i = static_cast<int>(position);
        const float fraction = position - float(i);
        return data[i] + fraction * (data[i + 1 == capacity ? 0 : i + 1] - data[i]);
    }
    void advance() noexcept { if (++index == static_cast<int>(data.size())) index = 0; }
    void push(float x) noexcept { data[index] = x; advance(); }
};

struct Channel
{
    Delay pre, history, comb[8], ap[4];
    float lpMemory[8] {};
    BiquadState bass, high, low;
    void prepare(float scale)
    {
        // Allow the size trim to take the longest comb beyond the game buffer.
        pre.prepare(int(4096 * scale) + 4);
        history.prepare(int(2048 * scale) + 4);
        for (auto& d : comb) d.prepare(int(6144 * scale) + 4);
        for (auto& d : ap) d.prepare(int(2120 * scale) + 4);
    }
    void clear() noexcept
    {
        pre.clear(); history.clear();
        for (auto& d : comb) d.clear();
        for (auto& d : ap) d.clear();
        for (auto& x : lpMemory) x = 0;
        bass = high = low = {};
    }
    float roomReturn(int ch, float feed, float size, float feedback, float damp, float diffusion) noexcept
    {
        static constexpr int lengths[2][8] { {1123,1201,1289,1367,1433,1499,1571,1627},
                                             {1126,1204,1292,1370,1436,1502,1574,1631} };
        static constexpr int allpass[2][4] { {557,443,337,227}, {561,446,341,231} };
        float acc = 0;
        for (int i = 0; i < 8; ++i)
        {
            const float out = comb[i].tap(float(lengths[ch][i]) * size);
            lpMemory[i] = out * (1.0f - damp) + lpMemory[i] * damp;
            comb[i].push(juce::jlimit(-0.80f, 0.80f, feed + lpMemory[i] * feedback));
            acc += lpMemory[i];
        }
        acc *= 7.0f;
        for (int i = 0; i < 4; ++i)
        {
            const float buf = ap[i].tap(float(allpass[ch][i]) * size);
            const float in = acc;
            acc = buf - diffusion * in;
            ap[i].push(in + diffusion * acc);
        }
        return acc;
    }
};
static float soft_knee_limit(float x, float knee, float max_val) {
    float ax = (x < 0.0f) ? -x : x;
    if (ax <= knee) return x;
    float span = max_val - knee;
    float u = (ax - knee) / (span + (ax - knee));
    float out = knee + span * u;
    return (x < 0.0f) ? -out : out;
}

float follow(float& env, float x, float rise, float fall) noexcept
{
    env += (x - env) * (x > env ? rise : fall);
    return env;
}

float detectorGain(float env, float threshold, float strength) noexcept
{
    const float over = env > threshold ? env - threshold : 0.0f;
    return 1.0f / (1.0f + strength * over);
}

template<typename T>
T dither(float sample, uint32_t& seed) noexcept
{
    if (!finiteValue(sample) || std::abs(sample) < 1.0e-24f) return T{};
    int exponent = 0;
    std::frexp(sample, &exponent);
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    const double noise = (static_cast<double>(seed) - 2147483648.0) * (sizeof(T) == 4 ? 5.5e-36 : 1.1e-44);
    return static_cast<T>(sample + std::ldexp(noise, exponent + 62));
}
}
