#pragma once
// Separação de uma música em cinco faixas (Spleeter no ONNX Runtime). Sem dependências de interface.
#include <functional>
#include <string>
#include <vector>

namespace cl
{
// Ordem das faixas devolvidas por separateStems.
inline const char* const stemNames[] { "Drum", "Bass", "Piano", "Vox", "Outros" };
constexpr int numStems = 5;
constexpr double separatorRate = 44100.0;

// `left`/`right` em 44,1 kHz; `modelPath` em UTF-8; a biblioteca do ONNX Runtime já carregada.
// Devolve numStems x 2 canais, ou vazio se o modelo não abrir.
std::vector<std::vector<float>> separateStems (const std::string& modelPath,
                                               const std::vector<float>& left, const std::vector<float>& right,
                                               int threads, const std::function<void (float)>& progress);
} // namespace cl
