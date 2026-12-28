#include "Separator.h"
#include "BeatThis.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <onnxruntime_c_api.h>

#if defined(_WIN32)
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
#endif

namespace cl
{
namespace
{
// O modelo foi treinado com janela de 4096, salto de 1024, as 1536 primeiras raias e blocos de 512 quadros.
constexpr int nFft = 4096, hop = 1024, bins = nFft / 2 + 1, modelBins = 1536, segment = 512;
constexpr int modelOrder[numStems] { 2, 3, 1, 0, 4 };   // o modelo devolve voz, piano, bateria, baixo, outros

void fft (std::vector<std::complex<float>>& a, const std::vector<std::complex<float>>& twiddle)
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
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < len / 2; ++k)
            {
                const auto u = a[i + k], v = a[i + k + len / 2] * twiddle[k * (n / len)];
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
}
} // namespace

std::vector<std::vector<float>> separateStems (const std::string& modelPath,
                                               const std::vector<float>& left, const std::vector<float>& right,
                                               int threads, const std::function<void (float)>& progress)
{
    const auto* api = static_cast<const OrtApi*> (beatthis::runtimeApi());
    const int total = (int) std::min (left.size(), right.size());
    if (api == nullptr || total < nFft) return {};

    OrtEnv* env = nullptr;
    OrtSessionOptions* options = nullptr;
    OrtSession* session = nullptr;
    OrtMemoryInfo* memory = nullptr;
    auto ok = [api] (OrtStatus* status)
    {
        if (status == nullptr) return true;
        api->ReleaseStatus (status);
        return false;
    };
    auto release = [&]
    {
        if (memory != nullptr) api->ReleaseMemoryInfo (memory);
        if (session != nullptr) api->ReleaseSession (session);
        if (options != nullptr) api->ReleaseSessionOptions (options);
        if (env != nullptr) api->ReleaseEnv (env);
    };
   #if defined(_WIN32)
    const int size = MultiByteToWideChar (CP_UTF8, 0, modelPath.c_str(), -1, nullptr, 0);
    std::wstring path ((size_t) std::max (size, 1), L'\0');
    MultiByteToWideChar (CP_UTF8, 0, modelPath.c_str(), -1, path.data(), size);
   #else
    const auto& path = modelPath;
   #endif
    if (! ok (api->CreateEnv (ORT_LOGGING_LEVEL_ERROR, "classic-live", &env))
        || ! ok (api->CreateSessionOptions (&options))
        || ! ok (api->SetIntraOpNumThreads (options, std::max (1, threads)))
        || ! ok (api->SetInterOpNumThreads (options, 1))
        || ! ok (api->SetSessionGraphOptimizationLevel (options, ORT_ENABLE_ALL))
        || ! ok (api->CreateSession (env, path.c_str(), options, &session))
        || ! ok (api->CreateCpuMemoryInfo (OrtArenaAllocator, OrtMemTypeDefault, &memory)))
    {
        release();
        return {};
    }

    const double pi = 3.14159265358979323846;
    std::vector<float> window (nFft);
    for (int i = 0; i < nFft; ++i) window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * pi * i / nFft));
    std::vector<std::complex<float>> twiddle (nFft / 2), buffer (nFft);
    for (int i = 0; i < nFft / 2; ++i)
        twiddle[(size_t) i] = { (float) std::cos (-2.0 * pi * i / nFft), (float) std::sin (-2.0 * pi * i / nFft) };

    // STFT centrada, com a borda espelhada
    const float* input[2] { left.data(), right.data() };
    auto sample = [&] (int ch, int i)
    {
        if (i < 0) i = -i;
        if (i >= total) i = 2 * (total - 1) - i;
        return input[ch][std::max (0, std::min (i, total - 1))];
    };
    const int frames = 1 + total / hop;
    std::vector<std::vector<float>> out ((size_t) numStems * 2, std::vector<float> ((size_t) total, 0.0f));
    std::vector<float> weight ((size_t) total, 0.0f);
    std::vector<std::complex<float>> spect ((size_t) 2 * segment * bins);
    std::vector<float> magnitude ((size_t) 2 * segment * modelBins), mask ((size_t) numStems * bins);

    for (int first = 0; first < frames; first += segment)
    {
        const int count = std::min (segment, frames - first);
        std::fill (magnitude.begin(), magnitude.end(), 0.0f);
        for (int ch = 0; ch < 2; ++ch)
            for (int f = 0; f < count; ++f)
            {
                const int start = (first + f) * hop - nFft / 2;
                for (int i = 0; i < nFft; ++i) buffer[(size_t) i] = { sample (ch, start + i) * window[(size_t) i], 0.0f };
                fft (buffer, twiddle);
                auto* row = &spect[(size_t) (ch * segment + f) * bins];
                std::copy (buffer.begin(), buffer.begin() + bins, row);
                for (int b = 0; b < modelBins; ++b) magnitude[(size_t) (ch * segment + f) * modelBins + (size_t) b] = std::abs (row[b]);
            }

        const int64_t shape[] { 1, 2, segment, modelBins };
        const char* inputName = nullptr;
        const char* outputName = nullptr;
        OrtAllocator* allocator = nullptr;
        char* in = nullptr;
        char* result = nullptr;
        OrtValue* tensor = nullptr;
        OrtValue* output = nullptr;
        float* estimate = nullptr;
        bool ran = ok (api->GetAllocatorWithDefaultOptions (&allocator))
                   && ok (api->SessionGetInputName (session, 0, allocator, &in))
                   && ok (api->SessionGetOutputName (session, 0, allocator, &result));
        inputName = in;
        outputName = result;
        ran = ran && ok (api->CreateTensorWithDataAsOrtValue (memory, magnitude.data(), magnitude.size() * sizeof (float),
                                                              shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &tensor));
        const OrtValue* inputs[] { tensor };
        ran = ran && ok (api->Run (session, nullptr, &inputName, inputs, 1, &outputName, 1, &output))
                  && ok (api->GetTensorMutableData (output, (void**) &estimate));

        if (ran)
            for (int ch = 0; ch < 2; ++ch)
                for (int f = 0; f < count; ++f)
                {
                    // máscara de cada faixa: energia estimada dela sobre a soma das cinco
                    const size_t at = (size_t) (ch * segment + f);
                    for (int b = 0; b < modelBins; ++b)
                    {
                        float power[numStems], sum = 1.0e-10f;
                        for (int s = 0; s < numStems; ++s)
                        {
                            const float e = estimate[((size_t) modelOrder[s] * 2 * segment + at) * modelBins + (size_t) b];
                            power[s] = e * e + 1.0e-10f / numStems;
                            sum += e * e;
                        }
                        for (int s = 0; s < numStems; ++s) mask[(size_t) s * bins + (size_t) b] = power[s] / sum;
                    }
                    // acima do que o modelo enxerga, repete a proporção média do quadro (assim as faixas somam a música)
                    for (int s = 0; s < numStems; ++s)
                    {
                        float* m = &mask[(size_t) s * bins];
                        float mean = 0;
                        for (int b = 0; b < modelBins; ++b) mean += m[b];
                        std::fill (m + modelBins, m + bins, mean / modelBins);
                    }

                    const int start = (first + f) * hop - nFft / 2;
                    const auto* row = &spect[at * bins];
                    for (int s = 0; s < numStems; ++s)
                    {
                        // volta ao tempo: a transformada inversa é a direta do conjugado
                        for (int b = 0; b < bins; ++b) buffer[(size_t) b] = std::conj (row[b] * mask[(size_t) s * bins + (size_t) b]);
                        for (int b = bins; b < nFft; ++b) buffer[(size_t) b] = std::conj (buffer[(size_t) (nFft - b)]);
                        fft (buffer, twiddle);
                        float* dest = out[(size_t) (s * 2 + ch)].data();
                        for (int i = std::max (0, -start); i < nFft && start + i < total; ++i)
                            dest[start + i] += buffer[(size_t) i].real() / (float) nFft * window[(size_t) i];
                    }
                    if (ch == 0)
                        for (int i = std::max (0, -start); i < nFft && start + i < total; ++i)
                            weight[(size_t) (start + i)] += window[(size_t) i] * window[(size_t) i];
                }

        if (output != nullptr) api->ReleaseValue (output);
        if (tensor != nullptr) api->ReleaseValue (tensor);
        if (in != nullptr) allocator->Free (allocator, in);
        if (result != nullptr) allocator->Free (allocator, result);
        if (! ran)
        {
            release();
            return {};
        }
        progress ((float) (first + count) / (float) frames);
    }
    release();

    for (auto& channel : out)
        for (int i = 0; i < total; ++i)
            if (weight[(size_t) i] > 1.0e-6f)
                channel[(size_t) i] /= weight[(size_t) i];
    return out;
}
} // namespace cl
