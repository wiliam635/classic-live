#pragma once
// Batidas com o modelo Beat This! (CPJKU, MIT) rodando no ONNX Runtime (Microsoft, MIT).
// Só C++ padrão: a biblioteca do ONNX Runtime é carregada na hora; se faltar, quem chama usa o detector antigo.
#include <atomic>
#include <string>
#include <vector>

namespace cl::beatthis
{
constexpr double sampleRate = 22050.0;   // o modelo espera áudio mono em 22050 Hz
constexpr int fps = 50;

// Carrega a biblioteca do ONNX Runtime (caminho em UTF-8). Só a primeira chamada tenta de fato.
bool loadRuntime (const std::string& path);

// O OrtApi carregado (nulo se loadRuntime falhou); também usado pela separação de faixas.
const void* runtimeApi();

// Espectrograma log-mel de 128 faixas, 50 quadros por segundo (como no treino do modelo).
std::vector<float> spectrogram (const std::vector<float>& mono, const std::vector<float>& filterbank, int& frames);

// Ativação de batida por quadro (logit), passando o modelo em blocos de 30 s.
std::vector<float> activation (const std::vector<float>& spect, int frames, const std::vector<char>& model,
                               const std::atomic<bool>& cancel, std::string& error);

// Picos da ativação e grade regular que segue o andamento local (segundos).
std::vector<double> peaks (const std::vector<float>& logits);
std::vector<double> grid (const std::vector<float>& logits);

// Tudo junto: áudio mono em 22050 Hz → batidas em segundos. Vazio se não deu.
std::vector<double> detect (const std::vector<float>& mono, const std::vector<char>& model,
                            const std::vector<float>& filterbank, const std::atomic<bool>& cancel, std::string& error);
} // namespace cl::beatthis
