#pragma once
// Separação de uma música em quatro faixas (demucs.cpp). Sem dependências de interface.
#include <functional>
#include <string>
#include <vector>

namespace cl
{
// Ordem das faixas devolvidas pelo modelo.
inline const char* const stemNames[] { "Drum", "Bass", "Outros", "Vox", "Guitar", "Piano" };
constexpr int numStems = 6;
constexpr double separatorRate = 44100.0;

// `left`/`right` em 44,1 kHz. Devolve numStems x 2 canais, ou vazio se o modelo não abrir.
std::vector<std::vector<float>> separateStems (const std::string& modelPath,
                                               const std::vector<float>& left, const std::vector<float>& right,
                                               int threads, const std::function<void (float)>& progress);
} // namespace cl
