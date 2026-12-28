#pragma once
// Equalizador paramétrico de 8 bandas com analisador de espectro (motor de áudio).
//
// Sinos, cortes, passa-banda e rejeita-faixa usam biquads "casados" com a resposta analógica
// (M. Vicanek, "Matched Second Order Digital Filters"): a curva não se deforma perto do limite
// superior do áudio. Os shelves seguem as fórmulas de R. Bristow-Johnson.
#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>

namespace cl
{
namespace eqType  { enum { bell, lowShelf, highShelf, lowCut, highCut, notch, bandPass, count }; }
namespace eqPlace { enum { stereo, left, right, mid, side, count }; }

constexpr int eqBands = 8;
constexpr int eqStages = 4;      // cortes de até 48 dB por oitava

struct EqBand
{
    std::atomic<bool> used { false }, on { true };
    std::atomic<int> type { eqType::bell };
    std::atomic<float> freq { 1000.0f }, gainDb { 0.0f }, q { 1.0f };
    std::atomic<int> slope { 12 };                 // dB por oitava, só para os cortes
    std::atomic<int> place { eqPlace::stereo };
};

inline bool eqHasGain (int type) { return type == eqType::bell || type == eqType::lowShelf || type == eqType::highShelf; }
inline bool eqIsCut (int type)   { return type == eqType::lowCut || type == eqType::highCut; }

struct Biquad { double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0; };

struct EqDesign
{
    std::array<Biquad, eqStages> stage {};
    int count = 0;

    double magnitude (double freq, double rate) const
    {
        const double w = 2.0 * juce::MathConstants<double>::pi * juce::jlimit (1.0, rate * 0.4999, freq) / rate;
        const std::complex<double> z1 = std::polar (1.0, -w), z2 = z1 * z1;
        double m = 1.0;
        for (int i = 0; i < count; ++i)
        {
            const auto& s = stage[(size_t) i];
            m *= std::abs ((s.b0 + s.b1 * z1 + s.b2 * z2) / (1.0 + s.a1 * z1 + s.a2 * z2));
        }
        return m;
    }
};

inline Biquad eqBiquad (int type, double freq, double gainDb, double q, double rate)
{
    const double pi = juce::MathConstants<double>::pi;
    const double w0 = 2.0 * pi * juce::jlimit (10.0, rate * 0.49, freq) / rate;
    q = juce::jlimit (0.05, 40.0, q);
    Biquad f;

    if (type == eqType::lowShelf || type == eqType::highShelf)
    {
        const double A = std::pow (10.0, gainDb / 40.0), c = std::cos (w0), alpha = std::sin (w0) / (2.0 * q);
        const double k = 2.0 * std::sqrt (A) * alpha, s = type == eqType::lowShelf ? 1.0 : -1.0;
        const double a0 = (A + 1.0) + s * (A - 1.0) * c + k;
        f.b0 = A * ((A + 1.0) - s * (A - 1.0) * c + k) / a0;
        f.b1 = 2.0 * s * A * ((A - 1.0) - s * (A + 1.0) * c) / a0;
        f.b2 = A * ((A + 1.0) - s * (A - 1.0) * c - k) / a0;
        f.a1 = -2.0 * s * ((A - 1.0) + s * (A + 1.0) * c) / a0;
        f.a2 = ((A + 1.0) + s * (A - 1.0) * c - k) / a0;
        return f;
    }

    const double A = type == eqType::bell ? std::pow (10.0, gainDb / 40.0) : 1.0;
    const double damping = 1.0 / (2.0 * A * q);
    f.a2 = std::exp (-2.0 * damping * w0);
    f.a1 = -2.0 * std::exp (-damping * w0) * (damping <= 1.0 ? std::cos (std::sqrt (1.0 - damping * damping) * w0)
                                                            : std::cosh (std::sqrt (damping * damping - 1.0) * w0));
    const double A0 = (1.0 + f.a1 + f.a2) * (1.0 + f.a1 + f.a2), A1 = (1.0 - f.a1 + f.a2) * (1.0 - f.a1 + f.a2), A2 = -4.0 * f.a2;
    const double p1 = std::sin (w0 * 0.5) * std::sin (w0 * 0.5), p0 = 1.0 - p1, p2 = 4.0 * p0 * p1;
    const double atW0 = A0 * p0 + A1 * p1 + A2 * p2;
    const auto root = [] (double v) { return std::sqrt (juce::jmax (0.0, v)); };

    switch (type)
    {
        case eqType::bell:
        {
            const double G = A * A, R1 = atW0 * G * G, R2 = (-A0 + A1 + 4.0 * (p0 - p1) * A2) * G * G;
            const double B0 = A0, B2 = (R1 - R2 * p1 - B0) / (4.0 * p1 * p1), B1 = R2 + B0 + 4.0 * (p1 - p0) * B2;
            const double W = 0.5 * (root (B0) + root (B1));
            f.b0 = 0.5 * (W + root (W * W + B2));
            f.b1 = 0.5 * (root (B0) - root (B1));
            f.b2 = -B2 / (4.0 * f.b0);
            break;
        }
        case eqType::lowCut:
            f.b0 = root (atW0) * q / (4.0 * p1);
            f.b1 = -2.0 * f.b0;
            f.b2 = f.b0;
            break;
        case eqType::highCut:
        {
            const double R1 = atW0 * q * q, B0 = A0, B1 = (R1 - B0 * p0) / p1;
            f.b0 = 0.5 * (root (B0) + root (B1));
            f.b1 = root (B0) - f.b0;
            f.b2 = 0.0;
            break;
        }
        case eqType::bandPass:
        {
            const double R1 = atW0, R2 = -A0 + A1 + 4.0 * (p0 - p1) * A2;
            const double B2 = (R1 - R2 * p1) / (4.0 * p1 * p1), B1 = R2 + 4.0 * (p1 - p0) * B2;
            f.b1 = -0.5 * root (B1);
            f.b0 = 0.5 * (root (B2 + f.b1 * f.b1) - f.b1);
            f.b2 = -f.b0 - f.b1;
            break;
        }
        default:    // rejeita-faixa: zeros em w0, ganho 1 nos graves
        {
            const double g = (1.0 + f.a1 + f.a2) / (2.0 - 2.0 * std::cos (w0));
            f.b0 = g;
            f.b1 = -2.0 * std::cos (w0) * g;
            f.b2 = g;
            break;
        }
    }
    return f;
}

inline EqDesign eqDesign (int type, double freq, double gainDb, double q, int slope, double rate)
{
    EqDesign d;
    if (! eqIsCut (type))
    {
        d.count = 1;
        d.stage[0] = eqBiquad (type, freq, gainDb, q, rate);
        return d;
    }
    // Butterworth de ordem par; o Q escolhido realça o joelho (0,71 = plano)
    d.count = juce::jlimit (1, eqStages, slope / 12);
    for (int i = 0; i < d.count; ++i)
    {
        double stageQ = 1.0 / (2.0 * std::cos ((2.0 * i + 1.0) * juce::MathConstants<double>::pi / (4.0 * d.count)));
        if (i == d.count - 1) stageQ *= q / 0.70710678;
        d.stage[(size_t) i] = eqBiquad (type, freq, 0.0, stageQ, rate);
    }
    return d;
}

// Amostras para o analisador: o áudio escreve, a tela lê.
class SpectrumTap
{
public:
    void push (const float* l, const float* r, int n)
    {
        const auto scope = fifo.write (juce::jmin (n, fifo.getFreeSpace()));
        int i = 0;
        scope.forEach ([this, l, r, &i] (int index) { data[(size_t) index] = 0.5f * (l[i] + r[i]); ++i; });
    }
    int pull (float* dest, int max)
    {
        const auto scope = fifo.read (juce::jmin (max, fifo.getNumReady()));
        int i = 0;
        scope.forEach ([this, dest, &i] (int index) { dest[i++] = data[(size_t) index]; });
        return i;
    }

private:
    juce::AbstractFifo fifo { 16384 };
    std::array<float, 16384> data {};
};

class Eq
{
public:
    std::array<EqBand, eqBands> bands;
    std::atomic<bool> bypass { false };
    std::atomic<float> outputDb { 0.0f };
    std::atomic<int> solo { -1 };                  // banda ouvida sozinha (não é salvo)
    std::atomic<bool> analyse { false };           // ligado só com a janela aberta
    std::atomic<double> sampleRate { 48000.0 };
    SpectrumTap before, after;

    bool active() const
    {
        if (bypass.load()) return false;
        if (std::abs (outputDb.load()) > 0.01f) return true;
        for (auto& b : bands)
            if (b.used.load() && b.on.load()) return true;
        return false;
    }

    int addBand (int type, float freq, float gainDb = 0.0f, float q = 1.0f)
    {
        for (int i = 0; i < eqBands; ++i)
        {
            auto& b = bands[(size_t) i];
            if (b.used.load()) continue;
            b.type = type; b.freq = freq; b.gainDb = gainDb; b.q = q; b.slope = 12; b.place = eqPlace::stereo;
            b.on = true;
            b.used = true;
            return i;
        }
        return -1;
    }

    void reset()
    {
        for (auto& b : bands) b.used = false;
        outputDb = 0.0f;
        bypass = false;
        solo = -1;
    }

    // Copia os ajustes (A/B, desfazer).
    void copyFrom (const Eq& other)
    {
        for (size_t i = 0; i < bands.size(); ++i)
        {
            auto& d = bands[i];
            auto& s = other.bands[i];
            d.used = s.used.load(); d.on = s.on.load(); d.type = s.type.load(); d.freq = s.freq.load();
            d.gainDb = s.gainDb.load(); d.q = s.q.load(); d.slope = s.slope.load(); d.place = s.place.load();
        }
        outputDb = other.outputDb.load();
    }

    // Thread de áudio: processa `n` amostras estéreo no próprio buffer.
    void process (float* left, float* right, int n, double rate)
    {
        sampleRate = rate;
        const bool watched = analyse.load();
        if (watched) before.push (left, right, n);
        run (left, right, n, rate);
        if (watched) after.push (left, right, n);
    }

private:
    struct State { double z1 = 0.0, z2 = 0.0; };
    struct Running
    {
        bool live = false;
        int type = 0, slope = 12, place = 0;
        double freq = 1000.0, gain = 0.0, q = 1.0;
        EqDesign design;
        std::array<std::array<State, eqStages>, 2> state {};
    };
    std::array<Running, eqBands> running {};
    float outputGain = 1.0f;

    static double tick (const Biquad& f, State& s, double x)
    {
        const double y = f.b0 * x + s.z1;
        s.z1 = f.b1 * x - f.a1 * y + s.z2;
        s.z2 = f.b2 * x - f.a2 * y;
        return y;
    }

    static void filter (Running& r, int channel, float* data, int n)
    {
        for (int k = 0; k < r.design.count; ++k)
        {
            auto s = r.state[(size_t) channel][(size_t) k];
            const auto& f = r.design.stage[(size_t) k];
            for (int i = 0; i < n; ++i) data[i] = (float) tick (f, s, data[i]);
            if (! std::isfinite (s.z1) || ! std::isfinite (s.z2)) s = {};
            r.state[(size_t) channel][(size_t) k] = s;
        }
    }

    void run (float* left, float* right, int n, double rate)
    {
        const float target = bypass.load() ? 1.0f : juce::Decibels::decibelsToGain (outputDb.load());
        const int listening = solo.load();

        // Blocos de 32 amostras: os parâmetros deslizam até o destino, sem estalos ao arrastar.
        for (int start = 0; start < n; start += 32)
        {
            const int count = juce::jmin (32, n - start);
            float* l = left + start;
            float* r = right + start;
            const double step = 1.0 - std::exp (-count / (0.02 * rate));

            for (int i = 0; i < eqBands; ++i)
            {
                auto& band = bands[(size_t) i];
                auto& run_ = running[(size_t) i];
                const bool listen = listening == i && band.used.load();
                const bool wanted = listening >= 0 ? listen : (band.used.load() && band.on.load() && ! bypass.load());
                if (! wanted) { run_.live = false; continue; }

                const int type = listen ? (int) eqType::bandPass : band.type.load();
                const int slope = band.slope.load(), place = listen ? (int) eqPlace::stereo : band.place.load();
                const double freq = band.freq.load(), gain = band.gainDb.load(), q = band.q.load();
                const bool fresh = ! run_.live || run_.type != type || run_.slope != slope || run_.place != place;
                if (fresh)
                {
                    run_.state = {};
                    run_.freq = freq; run_.gain = gain; run_.q = q;
                    run_.type = type; run_.slope = slope; run_.place = place;
                    run_.live = true;
                }
                if (fresh || run_.freq != freq || run_.gain != gain || run_.q != q)
                {
                    auto glide = [step] (double& value, double goal) { value += (goal - value) * step; if (std::abs (value - goal) < 1e-4) value = goal; };
                    double lf = std::log (run_.freq), lq = std::log (run_.q);
                    glide (lf, std::log (freq)); glide (lq, std::log (q)); glide (run_.gain, gain);
                    run_.freq = std::abs (std::exp (lf) - freq) < 0.01 ? freq : std::exp (lf);
                    run_.q = std::abs (std::exp (lq) - q) < 1e-4 ? q : std::exp (lq);
                    run_.design = eqDesign (type, run_.freq, run_.gain, run_.q, slope, rate);
                }

                if (place == eqPlace::stereo) { filter (run_, 0, l, count); filter (run_, 1, r, count); }
                else if (place == eqPlace::left)  filter (run_, 0, l, count);
                else if (place == eqPlace::right) filter (run_, 1, r, count);
                else
                {
                    float m[32], s[32];
                    for (int k = 0; k < count; ++k) m[k] = 0.5f * (l[k] + r[k]), s[k] = 0.5f * (l[k] - r[k]);
                    filter (run_, 0, place == eqPlace::mid ? m : s, count);
                    for (int k = 0; k < count; ++k) l[k] = m[k] + s[k], r[k] = m[k] - s[k];
                }
            }

            const float next = outputGain + (target - outputGain) * (float) step;
            if (std::abs (next - 1.0f) > 1e-6f || std::abs (outputGain - 1.0f) > 1e-6f)
                for (int k = 0; k < count; ++k)
                {
                    const float g = outputGain + (next - outputGain) * (float) (k + 1) / (float) count;
                    l[k] *= g;
                    r[k] *= g;
                }
            outputGain = next;
        }
    }
};

inline std::unique_ptr<juce::XmlElement> eqToXml (const Eq& eq)
{
    auto e = std::make_unique<juce::XmlElement> ("eq");
    e->setAttribute ("out", (double) eq.outputDb.load());
    e->setAttribute ("bypass", eq.bypass.load());
    for (int i = 0; i < eqBands; ++i)
    {
        const auto& b = eq.bands[(size_t) i];
        if (! b.used.load()) continue;
        auto* x = e->createNewChildElement ("band");
        x->setAttribute ("index", i);
        x->setAttribute ("on", b.on.load());
        x->setAttribute ("type", b.type.load());
        x->setAttribute ("freq", (double) b.freq.load());
        x->setAttribute ("gain", (double) b.gainDb.load());
        x->setAttribute ("q", (double) b.q.load());
        x->setAttribute ("slope", b.slope.load());
        x->setAttribute ("place", b.place.load());
    }
    return e;
}

// Só grava o EQ quando há algo ajustado.
inline void eqSave (juce::XmlElement& parent, const Eq& eq)
{
    bool any = eq.bypass.load() || std::abs (eq.outputDb.load()) > 0.01f;
    for (auto& b : eq.bands) any = any || b.used.load();
    if (any) parent.addChildElement (eqToXml (eq).release());
}

inline void eqLoad (const juce::XmlElement& parent, Eq& eq)
{
    eq.reset();
    auto* e = parent.getChildByName ("eq");
    if (e == nullptr) return;
    eq.outputDb = juce::jlimit (-24.0f, 24.0f, (float) e->getDoubleAttribute ("out"));
    eq.bypass = e->getBoolAttribute ("bypass");
    for (auto* x : e->getChildWithTagNameIterator ("band"))
    {
        const int i = x->getIntAttribute ("index", -1);
        if (! juce::isPositiveAndBelow (i, eqBands)) continue;
        auto& b = eq.bands[(size_t) i];
        b.on = x->getBoolAttribute ("on", true);
        b.type = juce::jlimit (0, eqType::count - 1, x->getIntAttribute ("type"));
        b.freq = juce::jlimit (20.0f, 20000.0f, (float) x->getDoubleAttribute ("freq", 1000.0));
        b.gainDb = juce::jlimit (-24.0f, 24.0f, (float) x->getDoubleAttribute ("gain"));
        b.q = juce::jlimit (0.1f, 18.0f, (float) x->getDoubleAttribute ("q", 1.0));
        b.slope = juce::jlimit (12, 48, x->getIntAttribute ("slope", 12));
        b.place = juce::jlimit (0, eqPlace::count - 1, x->getIntAttribute ("place"));
        b.used = true;
    }
}
} // namespace cl
