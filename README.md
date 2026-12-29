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
- **Mixer** (antigo modo VS): multitracks (arquivos, pasta ou .zip) em sincronia, com volume, mute, solo e saída por faixa.
- **Separar uma música** (Mixer) em Drum, Bass, Piano, Vox e Outros (a guitarra fica em Outros), no próprio computador; escolha o que ouvir com o mute de cada faixa. Na primeira vez baixa um modelo de 98 MB.
- **Músicas no Palco**: uma barra escolhe e toca as músicas do Mixer, e as faixas aparecem como canais ao lado dos instrumentos.
- **Blocos por faixa** (Mixer): com **Mover**, arraste um bloco para mudar de lugar (encaixa no compasso; Alt solta), dê duplo clique para cortá-lo e use Delete para excluir; **Tesoura** corta onde clicar. A qualquer momento, **Option (Alt) + Shift** transforma o cursor em tesoura (com Cmd/Ctrl junto, corta fora do compasso).
- **Edição de trechos** (ferramenta **Selecionar**): arraste sobre uma onda para selecionar um trecho (encaixa no compasso; Alt solta) e use **Cortar trecho**, **Repetir**, **Silenciar** (só aquela faixa) ou **Voltar som**. O clique direito num bloco de marcação corta ou repete a parte inteira. Os arquivos não são alterados; **Desfazer** e **Voltar a música ao original** desfazem.
- **Marcações da música** (Mixer): **+ Marcação** marca Intro, Verso, Refrão… no ponto onde a música está, encaixado no compasso. A tela mostra a parte atual e quanto falta para a próxima (também no Palco); clicar num bloco pula para ele, arrastar a divisa a move, o clique direito renomeia ou exclui, e ◀ ▶ aceitam MIDI CC.
- **Faixa de click**: ao separar uma música, um click é gerado nas batidas dela (botão **Gerar click** para as demais; **Tempo 1 ▸** ajusta o acento).
- **Saída por canal**: Master, L, R ou uma saída da placa, para faixas, instrumentos e metrônomo.
- **BPM automático** no Mixer: detecta as batidas da música, inclusive com andamento variável e nos trechos sem bateria, e o metrônomo as acompanha (÷2 e ×2 corrigem a leitura). Na primeira vez baixa um modelo de 190 MB.
- **Arpejador** (menu do canal › Arpejador…, também segue a música do Mixer): cada canal pode arpejar o que você toca. Modos Sobe, Desce, Sobe e desce, Desce e sobe, Aleatório, Ordem tocada e Acorde; velocidade de 1/4 a 1/32 (com tercinas), 1 a 4 oitavas, duração da nota, swing, intensidade fixa e Segurar (latch). Segue o andamento do metrônomo e respeita a faixa de teclas do canal, então dá para arpejar só a mão direita num teclado dividido.
- **Sequenciador** (botão Sequenciador em cada canal de instrumento, no Palco e no Mixer): escreve uma sequência para qualquer instrumento. Modo Notas: teclado completo, arraste para a direita para dar a duração da nota. Modo Bateria: uma linha por peça (bumbo, caixa, chimbais, toms, pratos, percussão). Grade de 1/4 a 1/32 e tercinas, 1 a 8 compassos de 2 a 7 tempos, intensidade de cada nota, Desfazer, modelos de bateria (Rock, Pop, Disco, Funk, Bossa nova, Balada), Importar e Exportar arquivo MIDI. Toca no canal escolhido em sincronia com o metrônomo; com uma música do Mixer tocando (com batidas detectadas), segue a música e entra no próximo compasso. A bateria passa pelo Mapa da bateria do canal (menu do canal › Mapa da bateria…).
- **Cenas**: cada patch guarda até 8 trechos (Intro, Verso, Refrão…) para todos os canais. A fileira Cenas do Palco troca todos juntos no próximo compasso, por clique ou MIDI CC (cada cena, próxima cena e parar). "+ Cena" copia a atual; botão direito renomeia ou apaga.
- **Editor de notas**: ferramenta Selecionar (mover, copiar, colar, duplicar, apagar, quantizar), escala destacada, "Só linhas usadas" e chance de cada nota tocar.
- **Gravação livre**: desmarque "Gravar encaixado na grade" para gravar como foi tocado. **Resgatar** traz a última frase tocada, mesmo sem ter apertado Gravar.
- **EQ paramétrico** (botão EQ nos canais, auxiliares, faixas da música e saída geral): 8 bandas (sino, shelves, cortes de 12 a 48 dB/oitava, rejeita-faixa e passa-faixa), cada uma em estéreo, esquerda, direita, Mid ou Side; analisador de espectro antes e depois, edição com o mouse, ouvir só a banda, comparação A/B e predefinições.
- **Trilhas do sequenciador** (☰ › Trilhas do sequenciador…): cada canal de instrumento é uma trilha, com Tocar, Gravar, mute, solo, Limpar e Editar. **Gravar** (também na tela do sequenciador) registra o que você toca, por cima do que já existe, ajustado à grade, com um compasso de contagem e o clique do metrônomo. A opção **Tocar e parar junto com este patch** liga as sequências à troca de cena. Todos os botões aceitam MIDI CC pelo botão direito. Pânico para tudo.\n- **Metrônomo** endereçável a qualquer saída da interface.
- Até **4 canais auxiliares** com efeitos, sends por canal.
- **Ajustes de patch**: program change e banco, transposição, compasso, andamento, cor, notas e corte do patch anterior.
- **MIDI CC pelo botão direito**: clique com o direito num fader, knob ou botão e mova o controle; dá para inverter o curso e remover.
- **Afinador**, **base de playback** por patch e **gravação** da saída em WAV.
- **Program change**, pedal ou teclado para trocar de patch; metrônomo, tap tempo e pânico.

## Como usar

1. Abra **Áudio e MIDI** e escolha a interface de áudio e o teclado controlador. No Windows, prefira ASIO.
2. Clique em **Buscar plug-ins** (uma vez, e depois de instalar plug-ins novos; os VST3 vêm primeiro). Para um só plug-in, use **+ Instrumento → Abrir arquivo VST3…**.
3. Crie patches com **+ Patch** e canais com **+ Instrumento** ou **+ Entrada de áudio**.
4. Clique no nome de um canal para split, transposição e entrada; clique no plug-in para abrir a janela dele; clique direito para bypass, trocar ou remover.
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

Usa o [Spleeter](https://github.com/deezer/spleeter) de 5 faixas (Deezer, MIT), convertido para ONNX em [PaulChana/divider-models](https://huggingface.co/PaulChana/divider-models), no ONNX Runtime e no processador. O modelo (98 MB) é baixado na primeira vez. Requer macOS 13.4+ no Mac.

## BPM

Usa o modelo [Beat This!](https://github.com/CPJKU/beat_this) (CPJKU, MIT), convertido para ONNX por [musetric/beat-this-onnx](https://huggingface.co/musetric/beat-this-onnx) (MIT), rodando no [ONNX Runtime](https://onnxruntime.ai) (Microsoft, MIT; requer macOS 13.4+ no Mac). Sem ele, ou com uma faixa de click, usa um detector próprio mais simples.

## Licença

AGPL-3.0 (ver `LICENSE`; componentes de terceiros em `THIRD_PARTY_NOTICES.md`). Usa [JUCE](https://juce.com) sob a AGPLv3. VST é marca da Steinberg; ASIO é marca e software da Steinberg.
Classic Live é um projeto independente, sem relação com a Apple ou o MainStage.
