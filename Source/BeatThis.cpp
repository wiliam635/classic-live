#include "BeatThis.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <memory>
#include <thread>
#include <onnxruntime_c_api.h>

#if defined(_WIN32)
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
#else
 #include <dlfcn.h>
#endif

namespace cl::beatthis
{
namespace
{
const OrtApi* api = nullptr;

constexpr int nFft = 1024, hop = 441, bins = nFft / 2 + 1, mels = 128;
constexpr int chunk = 1500, border = 6;

void fft (std::vector<std::complex<float>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap (a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double angle = -2.0 * 3.14159265358979323846 / (double) len;
        const std::complex<float> step ((float) std::cos (angle), (float) std::sin (angle));
        for (size_t i = 0; i < n; i += len)
        {
            std::complex<float> w (1.0f, 0.0f);
            for (size_t k = 0; k < len / 2; ++k)
            {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= step;
            }
        }
    }
}

float median (std::vector<double> v)
{
    std::sort (v.begin(), v.end());
    const size_t m = v.size() / 2;
    return (float) (v.size() % 2 ? v[m] : 0.5 * (v[m - 1] + v[m]));
}

// Libera o objeto do ONNX Runtime ao sair do escopo.
template <class T, void (*OrtApi::*Release) (T*)>
struct Owned
{
    T* p = nullptr;
    ~Owned() { if (p != nullptr) (api->*Release) (p); }
};

bool check (OrtStatus* status, std::string& error)
{
    if (status == nullptr) return true;
    error = api->GetErrorMessage (status);
    api->ReleaseStatus (status);
    return false;
}
} // namespace

bool loadRuntime (const std::string& path)
{
    static const bool loaded = [&path]
    {
       #if defined(_WIN32)
        const int size = MultiByteToWideChar (CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
        std::wstring wide ((size_t) std::max (size, 1), L'\0');
        MultiByteToWideChar (CP_UTF8, 0, path.c_str(), -1, wide.data(), size);
        // caminho completo: não pegar a onnxruntime.dll antiga que vem no Windows
        HMODULE library = LoadLibraryExW (wide.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        auto* get = library != nullptr ? (const OrtApiBase* (ORT_API_CALL*) (void)) (void*) GetProcAddress (library, "OrtGetApiBase") : nullptr;
       #else
        void* library = dlopen (path.c_str(), RTLD_NOW | RTLD_LOCAL);
        auto* get = library != nullptr ? (const OrtApiBase* (*) (void)) dlsym (library, "OrtGetApiBase") : nullptr;
       #endif
        if (get == nullptr) return false;
        api = get()->GetApi (ORT_API_VERSION);
        return api != nullptr;
    }();
    return loaded;
}

const void* runtimeApi() { return api; }

std::vector<float> spectrogram (const std::vector<float>& mono, const std::vector<float>& filterbank, int& frames)
{
    frames = 0;
    const int n = (int) mono.size();
    if (n <= nFft / 2 || filterbank.size() != (size_t) bins * mels) return {};
    // borda espelhada (sem repetir a amostra da ponta), janela Hann periódica
    auto at = [&] (int i)
    {
        if (i < 0) i = -i;
        if (i >= n) i = 2 * (n - 1) - i;
        return mono[(size_t) std::clamp (i, 0, n - 1)];
    };
    frames = 1 + n / hop;
    std::vector<float> window (nFft);
    for (int i = 0; i < nFft; ++i) window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * 3.14159265358979323846 * i / nFft));
    std::vector<float> spect ((size_t) frames * mels), magnitude (bins);
    std::vector<std::complex<float>> buffer (nFft);
    const float scale = 1.0f / std::sqrt ((float) nFft);
    for (int f = 0; f < frames; ++f)
    {
        const int start = f * hop - nFft / 2;
        for (int i = 0; i < nFft; ++i) buffer[(size_t) i] = { at (start + i) * window[(size_t) i], 0.0f };
        fft (buffer);
        for (int b = 0; b < bins; ++b) magnitude[(size_t) b] = std::abs (buffer[(size_t) b]) * scale;
        float* out = &spect[(size_t) f * mels];
        for (int b = 0; b < bins; ++b)
        {
            const float m = magnitude[(size_t) b];
            if (m == 0.0f) continue;
            const float* row = &filterbank[(size_t) b * mels];
            for (int k = 0; k < mels; ++k) out[k] += m * row[k];
        }
        for (int k = 0; k < mels; ++k) out[k] = std::log1p (1000.0f * out[k]);
    }
    return spect;
}

std::vector<float> activation (const std::vector<float>& spect, int frames, const std::vector<char>& model,
                               const std::atomic<bool>& cancel, std::string& error)
{
    if (api == nullptr) { error = "ONNX Runtime ausente"; return {}; }
    Owned<OrtEnv, &OrtApi::ReleaseEnv> env;
    Owned<OrtSessionOptions, &OrtApi::ReleaseSessionOptions> options;
    Owned<OrtSession, &OrtApi::ReleaseSession> session;
    Owned<OrtMemoryInfo, &OrtApi::ReleaseMemoryInfo> memory;
    const int threads = (int) std::clamp (std::thread::hardware_concurrency() / 2u, 1u, 4u);
    if (! check (api->CreateEnv (ORT_LOGGING_LEVEL_ERROR, "classic-live", &env.p), error)
        || ! check (api->CreateSessionOptions (&options.p), error)
        || ! check (api->SetIntraOpNumThreads (options.p, threads), error)
        || ! check (api->SetInterOpNumThreads (options.p, 1), error)
        || ! check (api->AddSessionConfigEntry (options.p, "session.intra_op.allow_spinning", "0"), error)
        || ! check (api->SetSessionGraphOptimizationLevel (options.p, ORT_ENABLE_ALL), error)
        || ! check (api->CreateSessionFromArray (env.p, model.data(), model.size(), options.p, &session.p), error)
        || ! check (api->CreateCpuMemoryInfo (OrtArenaAllocator, OrtMemTypeDefault, &memory.p), error))
        return {};

    std::vector<float> beat ((size_t) frames, std::numeric_limits<float>::quiet_NaN());
    std::vector<float> input ((size_t) chunk * mels);
    const int64_t shape[] { 1, chunk, mels };
    const char* inputNames[] { "spect" };
    const char* outputNames[] { "beat" };
    for (int s = -border; s < std::max (frames - border, 1 - border); s += chunk - 2 * border)
    {
        if (cancel) return {};
        std::fill (input.begin(), input.end(), 0.0f);
        const int a = std::max (s, 0), b = std::min (s + chunk, frames);
        std::copy (spect.begin() + (ptrdiff_t) a * mels, spect.begin() + (ptrdiff_t) b * mels, input.begin() + (ptrdiff_t) (a - s) * mels);

        Owned<OrtValue, &OrtApi::ReleaseValue> tensor, output;
        if (! check (api->CreateTensorWithDataAsOrtValue (memory.p, input.data(), input.size() * sizeof (float), shape, 3,
                                                          ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &tensor.p), error))
            return {};
        const OrtValue* inputs[] { tensor.p };
        if (! check (api->Run (session.p, nullptr, inputNames, inputs, 1, outputNames, 1, &output.p), error)) return {};
        float* logits = nullptr;
        if (! check (api->GetTensorMutableData (output.p, (void**) &logits), error)) return {};
        for (int i = border; i < chunk - border; ++i)   // a primeira janela que cobre o quadro vale
        {
            const int t = s + i;
            if (t >= 0 && t < frames && std::isnan (beat[(size_t) t])) beat[(size_t) t] = logits[i];
        }
    }
    for (auto& v : beat) if (std::isnan (v)) v = -10.0f;
    return beat;
}

std::vector<double> peaks (const std::vector<float>& logits)
{
    std::vector<double> keep;
    const int n = (int) logits.size();
    int last = -10;
    for (int i = 0; i < n; ++i)
    {
        if (logits[(size_t) i] <= 0.0f) continue;
        float top = logits[(size_t) i];
        for (int j = std::max (0, i - 3); j <= std::min (n - 1, i + 3); ++j) top = std::max (top, logits[(size_t) j]);
        if (logits[(size_t) i] != top || i - last <= 1) continue;
        keep.push_back (i / (double) fps);
        last = i;
    }
    return keep;
}

// O modelo às vezes dobra ou perde batidas por alguns segundos; a grade segura um pulso regular
// que acompanha a mediana local dos intervalos (±12 s), inclusive nos trechos sem bateria.
std::vector<double> grid (const std::vector<float>& logits)
{
    const auto raw = peaks (logits);
    const int frames = (int) logits.size();
    if (raw.size() < 3 || frames == 0) return raw;
    std::vector<double> gaps, mids;
    for (size_t i = 1; i < raw.size(); ++i) { gaps.push_back (raw[i] - raw[i - 1]); mids.push_back (0.5 * (raw[i] + raw[i - 1])); }
    const double global = median (gaps);
    std::vector<double> period ((size_t) frames);
    std::vector<double> closeGaps;
    for (int f = 0; f < frames; ++f)
    {
        const double t = f / (double) fps;
        closeGaps.clear();
        for (size_t i = 0; i < gaps.size(); ++i)
            if (std::abs (mids[i] - t) < 12.0 && gaps[i] > global / 1.4 && gaps[i] < global * 1.4) closeGaps.push_back (gaps[i]);
        period[(size_t) f] = (closeGaps.size() >= 4 ? median (closeGaps) : global) * fps;
    }

    std::vector<double> score ((size_t) frames, 0.0);
    std::vector<int> back ((size_t) frames, -1);
    for (int f = 0; f < frames; ++f)
    {
        const double p = period[(size_t) f];
        const int lo = std::max (0, (int) (f - 1.5 * p)), hi = std::max (0, (int) (f - 0.6 * p));
        double best = 0.0;
        for (int q = lo; q <= hi && q < f; ++q)
        {
            const double e = std::log ((f - q) / p), v = score[(size_t) q] - 200.0 * e * e;
            if (v > best) { best = v; back[(size_t) f] = q; }
        }
        score[(size_t) f] = 1.0 / (1.0 + std::exp (-(double) logits[(size_t) f])) + best;
    }
    const int tail = std::clamp ((int) (4.0 * period[(size_t) frames - 1]), 1, frames);
    int f = (int) (std::max_element (score.end() - tail, score.end()) - score.begin());
    std::vector<double> beats;
    for (; f >= 0; f = back[(size_t) f]) beats.push_back (f / (double) fps);
    std::reverse (beats.begin(), beats.end());

    // cada batida cai num quadro de 20 ms; uma reta pelas 4 vizinhas de cada lado tira esse degrau
    std::vector<double> smooth (beats.size());
    const int count = (int) beats.size();
    for (int i = 0; i < count; ++i)
    {
        const int a = std::max (0, i - 4), b = std::min (count - 1, i + 4);
        double mx = 0, my = 0;
        for (int j = a; j <= b; ++j) { mx += j; my += beats[(size_t) j]; }
        mx /= (b - a + 1); my /= (b - a + 1);
        double sxy = 0, sxx = 0;
        for (int j = a; j <= b; ++j) { sxy += (j - mx) * (beats[(size_t) j] - my); sxx += (j - mx) * (j - mx); }
        smooth[(size_t) i] = sxx > 0 ? my + sxy / sxx * (i - mx) : beats[(size_t) i];
    }
    return smooth;
}

std::vector<double> detect (const std::vector<float>& mono, const std::vector<char>& model,
                            const std::vector<float>& filterbank, const std::atomic<bool>& cancel, std::string& error)
{
    int frames = 0;
    const auto spect = spectrogram (mono, filterbank, frames);
    if (frames == 0 || cancel) return {};
    const auto logits = activation (spect, frames, model, cancel, error);
    if (logits.empty() || cancel) return {};
    return grid (logits);
}
} // namespace cl::beatthis
