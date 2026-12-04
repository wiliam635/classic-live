#include "Separator.h"
#include "model.hpp"
#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

namespace cl
{
std::vector<std::vector<float>> separateStems (const std::string& modelPath,
                                               const std::vector<float>& left, const std::vector<float>& right,
                                               int threads, const std::function<void (float)>& progress)
{
    const int total = (int) std::min (left.size(), right.size());
    demucscpp::demucs_model model {};
    if (total < 1024 || ! demucscpp::load_demucs_model (modelPath, &model) || ! model.is_4sources)
        return {};

    // a música é tratada em blocos curtos (memória constante), com sobra dos dois lados para emendar sem estalo
    const int overlap = (int) (separatorRate * 0.75);
    const int blocks = std::max (1, (total + (int) (separatorRate * 30.0) - 1) / (int) (separatorRate * 30.0));
    const int length = (total + blocks - 1) / blocks;
    threads = std::max (1, std::min (threads, blocks));

    std::vector<std::vector<float>> out ((size_t) numStems * 2, std::vector<float> ((size_t) total, 0.0f));
    std::vector<float> weight ((size_t) total, 0.0f), done ((size_t) blocks, 0.0f);
    std::mutex lock;
    std::atomic<int> next { 0 };
    std::vector<std::thread> pool;

    for (int t = 0; t < threads; ++t)
        pool.emplace_back ([&]
        {
          for (int block = next++; block < blocks; block = next++)
          {
            const int start = std::max (0, block * length - overlap);
            const int end = std::min (total, (block + 1) * length + overlap);
            if (end <= start) continue;
            Eigen::MatrixXf audio (2, end - start);
            for (int i = start; i < end; ++i)
            {
                audio (0, i - start) = left[(size_t) i];
                audio (1, i - start) = right[(size_t) i];
            }
            const auto result = demucscpp::demucs_inference (model, audio, [&, block] (float value, const std::string&)
            {
                const std::lock_guard<std::mutex> guard (lock);
                done[(size_t) block] = value;
                float sum = 0;
                for (float v : done) sum += v;
                progress (sum / (float) blocks);
            });

            const std::lock_guard<std::mutex> guard (lock);
            for (int i = start; i < end; ++i)
            {
                // rampa linear sobre a sobra compartilhada com o trecho vizinho
                float w = 1.0f;
                if (start > 0)   w = std::min (w, (float) (i - start + 1) / (float) (2 * overlap));
                if (end < total) w = std::min (w, (float) (end - i) / (float) (2 * overlap));
                weight[(size_t) i] += w;
                for (int s = 0; s < numStems; ++s)
                    for (int ch = 0; ch < 2; ++ch)
                        out[(size_t) (s * 2 + ch)][(size_t) i] += w * result (s, ch, i - start);
            }
          }
        });

    for (auto& thread : pool)
        thread.join();

    for (auto& channel : out)
        for (int i = 0; i < total; ++i)
            if (weight[(size_t) i] > 0.0f)
                channel[(size_t) i] /= weight[(size_t) i];
    return out;
}
} // namespace cl
