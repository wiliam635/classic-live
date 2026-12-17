# Classic Live

O Classic Live não traz instrumentos nem efeitos próprios: os sons vêm dos seus plug-ins VST3 e Audio Unit.

Host de palco para Mac e Windows: toque instrumentos virtuais e efeitos ao vivo, organizados em sets e patches.

![Classic Live](docs/tela.png)

## O que faz

- **Concerto → sets → patches**, com troca instantânea: todos os plug-ins ficam carregados e o patch anterior termina de soar (notas, sustain e caudas).
- **Plug-ins VST3** (Mac e Windows) e **Audio Unit** (Mac). A busca roda em um processo separado.
- **Mixer** por patch: instrumento + efeitos, volume, pan, saída de áudio, mute, solo. Cada canal tem uma cor (botão do nome do canal › Cor do canal).
- **Snapshots** por patch (Verse, Chorus, Bridge…): guardam volume, pan, mute, solo e efeitos ligados de todos os canais e voltam com um clique. Botão direito no snapshot: atualizar, renomear, excluir ou atribuir um MIDI CC.
- **Tocar em / Ouvir em**: o patch é transposto da diferença entre os dois tons, sem mexer nos canais.
- **Travar patch**: ignora trocas de patch (lista, Prev/Next, MIDI) até destravar.
- **Teclas por canal**: faixa de teclas de cada canal de instrumento, sobre um teclado só para olhar.
- **Split e layer**: faixa de teclado, faixa de intensidade, transposição, canal MIDI e sustain por canal.
- **Canais de áudio** para guitarra, voz ou outro instrumento, com efeitos.
- **Canais do concerto**, sempre ativos em qualquer patch.
- **Modo VS**: multitracks (arquivos, pasta ou .zip) em sincronia, com volume, mute, solo e saída por faixa.
- **Separar uma música** (modo VS) em Drum, Bass, Guitar, Piano, Vox e Outros, no próprio computador; escolha o que ouvir com o mute de cada faixa. Na primeira vez baixa um modelo de 84 MB.
- **BPM automático** no modo VS: detecta as batidas da música, inclusive com andamento variável e nos trechos sem bateria, e o metrônomo as acompanha (÷2 e ×2 corrigem a leitura). Na primeira vez baixa um modelo de 190 MB.
- **Arpejador** (menu do canal › Arpejador…): cada canal pode arpejar o que você toca. Modos Sobe, Desce, Sobe e desce, Desce e sobe, Aleatório, Ordem tocada e Acorde; velocidade de 1/4 a 1/32 (com tercinas), 1 a 4 oitavas, duração da nota, swing, intensidade fixa e Segurar (latch). Segue o andamento do metrônomo e respeita a faixa de teclas do canal, então dá para arpejar só a mão direita num teclado dividido.
- **Piano roll de bateria** (menu do canal › Piano roll de bateria…): escreva a bateria com o mouse, uma linha por peça (bumbo, caixa, chimbais, toms, pratos, percussão), grade de 1/4 a 1/32 e tercinas, 1 a 8 compassos de 2 a 7 tempos, intensidade de cada nota na faixa de baixo, Desfazer, modelos de partida (Rock, Pop, Disco, Funk, Bossa nova, Balada), Importar e Exportar arquivo MIDI. Toca no canal escolhido, em sincronia com o metrônomo (entra no próximo compasso) e passa pelo Mapa da bateria do canal.
- **Arranjo** (modo próprio, botão Arranjo, separado do Palco, com canais e lista de estilos só dele): toca estilos de teclado arranjador Yamaha (`.sty`, `.prs`, `.sst`, SFF1/SFF2, **sem proteção**; os `.cpf` e `.ppf` criptografados da Yamaha não abrem). O acorde da mão esquerda (teclas abaixo da divisão) comanda as faixas Bateria, Baixo, Acorde 1 e 2, Pad e Frases, cada uma num canal do mixer com o VST que você escolher (botão Criar canais, depois "+ instrumento"). Partes Intro A–C, Main A–D, Fill e Ending A–C, Sync Start, e todos os botões aceitam MIDI CC pelo botão direito. Mapa da bateria (menu do canal Bateria › Mapa da bateria…): diz em que nota o seu VST de bateria espera cada peça, com Aprender (toque a tecla) e Testar. O estilo só traz as notas: timbres e volumes do arquivo são ignorados.
- **Metrônomo** endereçável a qualquer saída da interface.
- Até **4 canais auxiliares** com efeitos, sends por canal.
- **Ajustes de patch**: program change e banco, transposição, compasso, andamento, cor, notas e corte do patch anterior.
- **MIDI CC pelo botão direito**: clique com o direito num fader, knob ou botão e mova o controle; dá para inverter o curso e remover.
- **Afinador**, **base de playback** por patch e **gravação** da saída em WAV.
- **Program change**, pedal ou teclado para trocar de patch; metrônomo, tap tempo e pânico.

## Como usar

1. Abra **Áudio e MIDI** e escolha a interface de áudio e o teclado controlador. No Windows, prefira ASIO.
2. Clique em **Buscar plug-ins** (uma vez, e depois de instalar plug-ins novos; os VST3 vêm primeiro). Para um só plug-in, use **+ Instrumento → Abrir arquivo VST3…**.
3. Crie patches com **+ Patch** e canais com **+ Instrumento** ou **+ Entrada de áudio**.
4. Clique no nome de um canal para split, transposição e entrada; clique no plug-in para abrir, trocar ou remover.
5. Cada fader tem sua saída no botão abaixo dele; o clique direito no fader liga um controle MIDI a ele.
6. Salve com `Cmd/Ctrl+S`.

Trocar de patch: clique na lista, setas, Page Up/Down, barra de espaço, program change ou CC mapeado.

Use fones ou abaixe o volume ao criar o primeiro canal de áudio com microfone, para evitar microfonia.

## Instalação

Os instaladores são gerados pelo GitHub Actions. Eles **não têm assinatura paga**:

- macOS: botão direito no `.pkg` → Abrir (ou Ajustes → Privacidade e Segurança → Abrir Mesmo Assim).
- Windows: no aviso do SmartScreen, “Mais informações” → “Executar assim mesmo”.

## Compilar

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build --config Release
```

```bash
ctest --test-dir build -C Release --output-on-failure
```

## Separação de faixas

Em Mac com Apple Silicon (macOS 14+) usa o chip gráfico, com o motor [demucs-mlx-swift](https://github.com/ssmall256/demucs-mlx-swift) (MIT, modelo de 160 MB). No Windows e em Mac Intel roda no processador, bem mais devagar. Nesses, usa [demucs.cpp](https://github.com/sevagh/demucs.cpp) (MIT), [Eigen](https://eigen.tuxfamily.org) (MPL2) e o modelo HTDemucs do projeto Demucs, baixado pelo usuário. O modelo foi treinado com o conjunto MUSDB18, liberado para uso educacional e de pesquisa.

## BPM

Usa o modelo [Beat This!](https://github.com/CPJKU/beat_this) (CPJKU, MIT), convertido para ONNX por [musetric/beat-this-onnx](https://huggingface.co/musetric/beat-this-onnx) (MIT), rodando no [ONNX Runtime](https://onnxruntime.ai) (Microsoft, MIT; requer macOS 13.4+ no Mac). Sem ele, ou com uma faixa de click, usa um detector próprio mais simples.

## Licença

AGPL-3.0 (ver `LICENSE`). Usa [JUCE](https://juce.com) sob a AGPLv3. VST é marca da Steinberg; ASIO é marca e software da Steinberg.
Classic Live é um projeto independente, sem relação com a Apple ou o MainStage.
