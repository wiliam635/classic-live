# Classic Live

Host de palco para Mac e Windows: toque instrumentos virtuais e efeitos ao vivo, organizados em sets e patches.

![Classic Live](docs/tela.png)

## O que faz

- **Concerto → sets → patches**, com troca instantânea: todos os plug-ins ficam carregados e o patch anterior termina de soar (notas, sustain e caudas).
- **Plug-ins VST3** (Mac e Windows) e **Audio Unit** (Mac). A busca roda em um processo separado.
- **Mixer** por patch: instrumento + efeitos, volume, pan, envio de reverb, mute, solo.
- **Split e layer**: faixa de teclado, faixa de intensidade, transposição, canal MIDI e sustain por canal.
- **Canais de áudio** para guitarra, voz ou outro instrumento, com efeitos.
- **Canais do concerto**, sempre ativos em qualquer patch.
- Até **4 canais auxiliares** com efeitos, sends por canal e **equalizador** em cada canal.
- **Ajustes de patch**: program change e banco, transposição, compasso, andamento, cor, notas e corte do patch anterior.
- **Atribuições e mapeamentos**: várias ações por controle, com mínimo, máximo e inversão.
- **Afinador**, **base de playback** por patch e **gravação** da saída em WAV.
- **8 knobs** por patch, ligados a parâmetros dos plug-ins e a controles MIDI (aprendizado).
- **Program change**, pedal ou teclado para trocar de patch; metrônomo, tap tempo e pânico.
- **Modo Apresentar** com nome do patch em tamanho grande.
- Instrumento e efeitos internos (Classic Keys, Classic Delay, Classic Reverb).

## Como usar

1. Abra **Áudio e MIDI** e escolha a interface de áudio e o teclado controlador. No Windows, prefira ASIO.
2. Clique em **Buscar plug-ins** (uma vez, e depois de instalar plug-ins novos; os VST3 vêm primeiro). Para um só plug-in, use **+ Instrumento → Abrir arquivo VST3…**.
3. Crie patches com **+ Patch** e canais com **+ Instrumento** ou **+ Entrada de áudio**.
4. Clique no nome de um canal para split, transposição e entrada; clique no plug-in para abrir, trocar ou remover.
5. Para um knob: clique no nome dele → **Atribuir mexendo no plug-in**. Para ligar o controlador: **Aprender controle MIDI**.
6. Salve com `Cmd/Ctrl+S` e use **Apresentar** no palco.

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

## Licença

AGPL-3.0 (ver `LICENSE`). Usa [JUCE](https://juce.com) sob a AGPLv3. VST é marca da Steinberg; ASIO é marca e software da Steinberg.
Classic Live é um projeto independente, sem relação com a Apple ou o MainStage.
