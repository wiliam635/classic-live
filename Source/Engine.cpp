#include "Engine.h"

namespace cl
{
Engine::Engine() : concert (std::make_unique<Concert>())
{
    bendValue.fill (8192);
    audioFormats.registerBasicFormats();
    diskThread.startThread();
    collector.reset (rate);
    prepare (rate, maxBlock);
}

Engine::~Engine()
{
    masterReference.clear();
    stopRecording();
    transport.setSource (nullptr);
}

bool Engine::loadTrack (const juce::File& file, bool loop)
{
    if (file != currentTrack)
    {
        transport.stop();
        transport.setSource (nullptr);
        trackSource.reset();
        currentTrack = juce::File();
        if (file == juce::File()) return true;
        auto* reader = audioFormats.createReaderFor (file);
        if (reader == nullptr) return false;
        const double sourceRate = reader->sampleRate;
        trackSource = std::make_unique<juce::AudioFormatReaderSource> (reader, true);
        transport.setSource (trackSource.get(), 65536, &diskThread, sourceRate);
        currentTrack = file;
    }
    if (trackSource != nullptr) trackSource->setLooping (loop);
    return true;
}

bool Engine::startRecording (const juce::File& file)
{
    stopRecording();
    file.getParentDirectory().createDirectory();
    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
    if (stream == nullptr) return false;
    juce::WavAudioFormat wav;
    auto formatWriter = wav.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                         .withSampleRate (rate)
                                                         .withNumChannels (2)
                                                         .withBitsPerSample (24));
    if (formatWriter == nullptr) return false;
    auto threaded = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (formatWriter.release(), diskThread, 1 << 17);
    const juce::ScopedLock sl (recordLock);
    writer = std::move (threaded);
    recording = true;
    return true;
}

void Engine::stopRecording()
{
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> old;
    {
        const juce::ScopedLock sl (recordLock);
        old = std::move (writer);
        recording = false;
    }
}

void Engine::copyTunerSamples (std::vector<float>& out) const
{
    out.resize (4096);
    const int end = tunerWrite.load();
    for (int i = 0; i < (int) out.size(); ++i)
        out[(size_t) i] = tunerRing[(size_t) ((end - (int) out.size() + i + tunerSize) % tunerSize)].load();
}

void Engine::prepare (double sr, int block)
{
    const juce::ScopedLock sl (lock);
    rate = sr > 0 ? sr : 44100.0;
    maxBlock = juce::jmax (32, block);
    mix.setSize (2, maxBlock);
    stripBuffer.setSize (2, maxBlock);
    trackBuffer.setSize (2, maxBlock);
    direct.setSize (maxOutputs, maxBlock);
    clickBuffer.setSize (1, maxBlock);
    multitrack.prepare (maxBlock);
    for (auto& bus : auxBus) bus.setSize (2, maxBlock);
    transport.prepareToPlay (maxBlock, rate);
    if (recording) stopRecording();
    collector.reset (rate);
    chunkMidi.ensureSize (4096);
    liveMidi.ensureSize (4096);

    for (auto* patch : concert->everyPatch())
        for (auto& strip : patch->strips)
        {
            strip->midi.ensureSize (4096);
            strip->slotMidi.ensureSize (4096);
            for (auto& slot : strip->slots)
                prepareSlot (*slot);
        }
}

void Engine::prepareSlot (Slot& slot)
{
    if (slot.plugin == nullptr) return;
    auto& p = *slot.plugin;
    p.releaseResources();
    p.setPlayHead (this);
    p.setRateAndBufferSizeDetails (rate, maxBlock);
    p.prepareToPlay (rate, maxBlock);
    const int channels = juce::jmax (1, p.getTotalNumInputChannels(), p.getTotalNumOutputChannels());
    slot.scratch.setSize (channels, maxBlock);
}

void Engine::setConcert (std::unique_ptr<Concert> next)
{
    std::unique_ptr<Concert> old;
    {
        const juce::ScopedLock sl (lock);
        active = nullptr;
        ringing.fill (nullptr);
        multitrack.unload();
        old = std::move (concert);
        concert = std::move (next);
    }
    setMappedControllers (concert->mappings);
}

void Engine::activate (Patch* next)
{
    const juce::ScopedLock sl (lock);
    auto* previous = active.load();
    if (previous == next) return;

    bool wasRinging = false;
    for (auto& r : ringing)
        if (r == next) { r = nullptr; wasRinging = true; }

    if (previous != nullptr)
    {
        previous->releasedSamples = previous->silentSamples = 0;
        previous->cutting = next != nullptr && next->instantSilence;
        int free = -1;
        for (int i = 0; i < maxRinging; ++i)
            if (ringing[(size_t) i] == nullptr) { free = i; break; }
        if (free < 0)
        {
            flushPatch (*ringing[0]);
            for (int i = 1; i < maxRinging; ++i)
                ringing[(size_t) i - 1] = ringing[(size_t) i];
            free = maxRinging - 1;
        }
        ringing[(size_t) free] = previous;
    }

    if (next != nullptr)
    {
        if (! wasRinging) flushPatch (*next);
        if (next->bpm > 0) bpm = next->bpm;
        if (next->beats > 0) beatsPerBar = next->beats;
        next->cutting = false;
    }
    if (previous != nullptr)
        for (auto& strip : previous->strips)
        {
            strip->seq.recording = false;
            if (previous->seqFollow) strip->seq.running = false;
        }
    if (next != nullptr)      // os canais do concerto passam para a cena do patch
        for (auto& strip : concert->global->strips)
        {
            if (strip->seq.running.load()) strip->seq.queued = next->scene;
            else strip->seq.setScene (next->scene);
        }
    if (next != nullptr && next->seqFollow)
        for (auto& strip : next->strips)
            if (! strip->seq.empty()) { strip->seq.restart = true; strip->seq.running = true; }
    active = next;
    sendControllerState = true;
}

void Engine::flushPatch (Patch& patch)
{
    for (auto& strip : patch.strips)
    {
        for (auto& channel : strip->held) channel.fill (0);
        strip->heldCount = 0;
        strip->peak = 0.0f;
        for (auto& slot : strip->slots)
            if (slot->plugin != nullptr)
                slot->plugin->reset();
    }
}

void Engine::forget (Patch* patch)
{
    const juce::ScopedLock sl (lock);
    if (active.load() == patch) active = nullptr;
    for (auto& r : ringing)
        if (r == patch) r = nullptr;
}

void Engine::panic() { panicRequested = true; }

void Engine::setMappedControllers (const std::vector<Mapping>& map)
{
    for (auto& m : mapped) m = false;
    for (auto& entry : map)
        if (entry.cc >= 0 && entry.cc < 128)
            mapped[(size_t) entry.cc] = true;
}

void Engine::insertSlot (Strip& strip, int index, std::unique_ptr<Slot> slot)
{
    prepareSlot (*slot);
    const juce::ScopedLock sl (lock);
    index = juce::jlimit (0, (int) strip.slots.size(), index);
    strip.slots.insert (strip.slots.begin() + index, std::move (slot));
}

void Engine::removeSlot (Strip& strip, int index)
{
    std::unique_ptr<Slot> removed;
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (index, (int) strip.slots.size())) return;
    removed = std::move (strip.slots[(size_t) index]);
    strip.slots.erase (strip.slots.begin() + index);
}

std::unique_ptr<Strip> Engine::removeStrip (Patch& patch, int index)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (index, (int) patch.strips.size())) return {};
    auto removed = std::move (patch.strips[(size_t) index]);
    patch.strips.erase (patch.strips.begin() + index);
    if (&patch == concert->aux.get())    // os sends acompanham a nova posição dos auxiliares
        for (auto* other : concert->everyPatch())
            for (auto& strip : other->strips)
            {
                for (int a = index; a < numAux - 1; ++a)
                    strip->auxSend[(size_t) a] = strip->auxSend[(size_t) a + 1].load();
                strip->auxSend[numAux - 1] = 0.0f;
            }
    return removed;
}

void Engine::addStrip (Patch& patch, std::unique_ptr<Strip> strip)
{
    strip->midi.ensureSize (4096);
    strip->slotMidi.ensureSize (4096);
    for (auto& slot : strip->slots)
        prepareSlot (*slot);
    const juce::ScopedLock sl (lock);
    patch.strips.push_back (std::move (strip));
}

//==============================================================================
void Engine::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m)
{
    if (m.isActiveSense() || m.isMidiClock()) return;
    ++midiActivity;

    if (m.isController() && m.getControllerNumber() == 0)  bankMsb = m.getControllerValue();
    if (m.isController() && m.getControllerNumber() == 32) bankLsb = m.getControllerValue();

    if (m.isProgramChange() || (m.isController() && (learning || mapped[(size_t) m.getControllerNumber()])))
    {
        juce::WeakReference<Engine> self (this);
        juce::MessageManager::callAsync ([self, m]
        {
            if (self == nullptr) return;
            if (m.isProgramChange()) { if (self->onProgramChange) self->onProgramChange (m.getProgramChangeNumber()); }
            else if (self->onMappedController) self->onMappedController (m.getControllerNumber(), m.getControllerValue());
        });
        return;
    }

    if (learningNote && m.isNoteOn())
    {
        learnedNote = m.getNoteNumber();
        learningNote = false;
        return;
    }

    auto stamped = m;
    if (stamped.getTimeStamp() == 0)
        stamped.setTimeStamp (juce::Time::getMillisecondCounterHiRes() * 0.001);
    collector.addMessageToQueue (stamped);
}

void Engine::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    prepare (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
}

void Engine::audioDeviceIOCallbackWithContext (const float* const* input, int numIn, float* const* output,
                                               int numOut, int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    ++callbackCount;
    liveMidi.clear();
    collector.removeNextBlockOfMessages (liveMidi, numSamples);
    process (input, numIn, output, numOut, numSamples, liveMidi);
}

juce::Optional<juce::AudioPlayHead::PositionInfo> Engine::getPosition() const
{
    PositionInfo info;
    info.setBpm (bpm.load());
    info.setTimeSignature (TimeSignature { beatsPerBar.load(), 4 });
    info.setTimeInSamples (samplePosition);
    info.setTimeInSeconds ((double) samplePosition / rate);
    info.setPpqPosition (beatPosition);
    info.setPpqPositionOfLastBarStart (std::floor (beatPosition / beatsPerBar) * beatsPerBar);
    info.setIsPlaying (true);
    return info;
}

void Engine::process (const float* const* input, int numIn, float* const* output, int numOut,
                      int numSamples, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    for (int ch = 0; ch < numOut; ++ch)
        juce::FloatVectorOperations::clear (output[ch], numSamples);

    const juce::ScopedTryLock sl (lock);
    if (! sl.isLocked()) return;

    for (int offset = 0; offset < numSamples; offset += maxBlock)
    {
        const int n = juce::jmin (maxBlock, numSamples - offset);
        chunkMidi.clear();
        chunkMidi.addEvents (midi, offset, n, -offset);
        processBlockChunk (input, numIn, offset, n, chunkMidi);

        for (int ch = 0; ch < juce::jmin (2, numOut); ++ch)
            juce::FloatVectorOperations::copy (output[ch] + offset, mix.getReadPointer (ch), n);
        if (numOut == 1)
        {
            juce::FloatVectorOperations::add (output[0] + offset, mix.getReadPointer (1), n);
            juce::FloatVectorOperations::multiply (output[0] + offset, 0.5f, n);
        }

        // saídas endereçadas (metrônomo e faixas do VS), somadas depois da mixagem
        for (int ch = 0; ch < juce::jmin (maxOutputs, numOut); ++ch)
        {
            juce::FloatVectorOperations::add (output[ch] + offset, direct.getReadPointer (ch), n);
            juce::FloatVectorOperations::clip (output[ch] + offset, output[ch] + offset, -1.0f, 1.0f, n);
        }
    }
}

void Engine::processBlockChunk (const float* const* input, int numIn, int offset, int n,
                                const juce::MidiBuffer& midi)
{
    mix.clear();
    direct.clear();
    clickBuffer.clear();
    for (auto& bus : auxBus) bus.clear();

    // afinador: guarda a entrada escolhida
    const int tuned = tunerInput;
    if (tuned >= 0 && tuned < numIn && input[tuned] != nullptr)
    {
        int w = tunerWrite;
        for (int i = 0; i < n; ++i)
        {
            tunerRing[(size_t) w] = input[tuned][offset + i];
            w = (w + 1) % tunerSize;
        }
        tunerWrite = w;
    }
    const bool doPanic = panicRequested.exchange (false);

    for (const auto meta : midi)
    {
        const auto m = meta.getMessage();
        if (m.getChannel() < 1) continue;
        const auto c = (size_t) m.getChannel() - 1;
        if (m.isController() && m.getControllerNumber() == 64) pedalValue[c] = m.getControllerValue();
        if (m.isController() && m.getControllerNumber() == 1)  modValue[c] = m.getControllerValue();
        if (m.isPitchWheel()) bendValue[c] = m.getPitchWheelValue();
    }

    if (doPanic)
    {
        pedalValue.fill (0);
        modValue.fill (0);
        bendValue.fill (8192);
    }

    auto silence = [&] (Patch& patch)
    {
        for (auto& strip : patch.strips)
        {
            for (auto& channel : strip->held) channel.fill (0);
            strip->heldCount = 0;
            for (auto& slot : strip->slots)
                if (slot->plugin != nullptr)
                    slot->plugin->reset();
        }
    };

    auto* current = active.load();
    seqSoloing = seqRecording = false;
    for (auto* patch : { current, concert->global.get() })
        if (patch != nullptr)
            for (auto& strip : patch->strips)
            {
                if (doPanic) strip->seq.running = false, strip->seq.recording = false;
                seqSoloing = seqSoloing || strip->seq.solo.load();
                seqRecording = seqRecording || strip->seq.recording.load();
            }
    if (doPanic)
    {
        if (current != nullptr) silence (*current);
        for (auto& r : ringing)
            if (r != nullptr) { silence (*r); r = nullptr; }
        silence (*concert->global);
    }

    if (current != nullptr)
        processPatch (*current, Mode::active, input, numIn, offset, n, midi);
    processPatch (*concert->global, Mode::global, input, numIn, offset, n, midi);
    sendControllerState = false;

    for (auto& r : ringing)
    {
        if (r == nullptr) continue;
        const float peak = processPatch (*r, Mode::ringing, input, numIn, offset, n, midi);
        if (r->cutting)
        {
            r->cutting = false;
            r = nullptr;
            continue;
        }
        bool pedalDown = false;
        for (int v : pedalValue) pedalDown = pedalDown || v >= 64;
        if (heldNotes (*r) == 0 && ! pedalDown)
        {
            r->releasedSamples += n;
            r->silentSamples = peak < 0.0004f ? r->silentSamples + n : 0;
            if (r->silentSamples > (juce::int64) (rate * 0.7) || r->releasedSamples > (juce::int64) (rate * 12.0))
                r = nullptr;
        }
        else
            r->releasedSamples = r->silentSamples = 0;
    }

    // canais auxiliares
    for (int a = 0; a < juce::jmin (numAux, (int) concert->aux->strips.size()); ++a)
    {
        auto& strip = *concert->aux->strips[(size_t) a];
        strip.midi.clear();
        runChain (strip, auxBus[(size_t) a], n);
        finishStrip (strip, auxBus[(size_t) a], n, ! strip.mute);
    }

    // base de playback
    {
        juce::AudioBuffer<float> track (trackBuffer.getArrayOfWritePointers(), 2, n);
        track.clear();
        juce::AudioSourceChannelInfo info (&track, 0, n);
        transport.getNextAudioBlock (info);
        const float gain = juce::Decibels::decibelsToGain (trackDb.load(), -60.0f);
        for (int ch = 0; ch < 2; ++ch)
            mix.addFrom (ch, 0, track, ch, 0, n, gain);
    }
    // batida da música do modo VS que cai neste bloco (antes de o transporte avançar)
    int songBeat = -1;
    const bool followSong = multitrack.followsBeats();
    const int songBeatAt = followSong ? multitrack.beatInBlock (n, rate, songBeat) : -1;
    multitrack.process (mix, direct, n, rate);
    if (tuned >= 0 && tunerMutes) { mix.clear(); direct.clear(); }

    concert->masterEq.process (mix.getWritePointer (0), mix.getWritePointer (1), n, rate);
    mix.applyGain (0, n, juce::Decibels::decibelsToGain (concert->masterDb.load(), -60.0f));

    // metrônomo e posição do transporte
    const double beatsPerSample = bpm.load() / 60.0 / rate;
    for (int i = 0; i < n; ++i)
    {
        const double next = beatPosition + beatsPerSample;
        const bool beat = followSong ? i == songBeatAt : std::floor (next) != std::floor (beatPosition);
        if ((metronome || seqRecording) && beat)
        {
            const auto number = followSong ? (juce::int64) songBeat : (juce::int64) std::floor (next);
            clickEnv = 0.4f;
            clickFreq = number % juce::jmax (1, beatsPerBar.load()) == 0 ? 1760.0f : 1175.0f;
            clickPhase = 0;
        }
        beatPosition = next;
        if (clickEnv > 0.0005f)
        {
            clickPhase += clickFreq / rate;
            const float s = (float) std::sin (clickPhase * juce::MathConstants<double>::twoPi) * clickEnv;
            clickBuffer.setSample (0, i, s);
            clickEnv *= 0.997f;
        }
    }
    samplePosition += n;
    {
        const int destination = clickOutput;
        const float gain = juce::Decibels::decibelsToGain (clickDb.load(), -60.0f);
        route::add (destination, clickBuffer.getReadPointer (0), clickBuffer.getReadPointer (0), n, gain, mix, direct);
    }

    // proteção da saída: remove valores inválidos e limita em 0 dBFS
    float peak = 0.0f;
    for (int ch = 0; ch < 2; ++ch)
    {
        auto* data = mix.getWritePointer (ch);
        for (int i = 0; i < n; ++i)
        {
            data[i] = std::isfinite (data[i]) ? juce::jlimit (-1.0f, 1.0f, data[i]) : 0.0f;
            peak = juce::jmax (peak, std::abs (data[i]));
        }
    }
    masterPeak = juce::jmax (peak, masterPeak.load() * 0.93f);

    const juce::ScopedTryLock record (recordLock);
    if (record.isLocked() && writer != nullptr)
        writer->write (mix.getArrayOfReadPointers(), n);
}

int Engine::heldNotes (const Patch& patch)
{
    int total = 0;
    for (auto& strip : patch.strips)
        total += strip->heldCount;
    return total;
}

void Engine::releaseAll (Strip& strip, juce::MidiBuffer& out)
{
    for (int c = 0; c < 16; ++c)
        for (auto& note : strip.held[(size_t) c])
            if (note != 0)
            {
                out.addEvent (juce::MidiMessage::noteOff (c + 1, note - 1), 0);
                note = 0;
            }
    strip.heldCount = 0;
}

void Engine::routeMidi (Strip& strip, Mode mode, int patchTranspose, const juce::MidiBuffer& in, juce::MidiBuffer& out, bool skipRange)
{
    out.clear();
    const int wanted = strip.midiChannel.load();

    if (mode != Mode::ringing && sendControllerState)
        for (int c = 0; c < 16; ++c)
        {
            if (wanted != 0 && wanted != c + 1) continue;
            if (mode == Mode::global) continue;
            if (strip.sustain && pedalValue[(size_t) c] > 0) out.addEvent (juce::MidiMessage::controllerEvent (c + 1, 64, pedalValue[(size_t) c]), 0);
            if (modValue[(size_t) c] > 0)     out.addEvent (juce::MidiMessage::controllerEvent (c + 1, 1, modValue[(size_t) c]), 0);
            if (bendValue[(size_t) c] != 8192) out.addEvent (juce::MidiMessage::pitchWheel (c + 1, bendValue[(size_t) c]), 0);
        }

    for (const auto meta : in)
    {
        auto m = meta.getMessage();
        const int channel = m.getChannel();
        if (channel < 1 || (wanted != 0 && channel != wanted)) continue;
        auto& held = strip.held[(size_t) channel - 1];

        if (m.isNoteOn())
        {
            if (mode == Mode::ringing) continue;
            const int note = m.getNoteNumber(), velocity = m.getVelocity();
            if (! skipRange && (note < strip.keyLow || note > strip.keyHigh || velocity < strip.velLow || velocity > strip.velHigh)) continue;
            int target = note;
            if (strip.drumMapOn)
            {
                target = strip.drumMap[(size_t) note];
                if (target < 0) continue;
            }
            const int sent = target + strip.transpose + patchTranspose;
            if (sent < 0 || sent > 127) continue;
            if (held[(size_t) note] != 0)
                out.addEvent (juce::MidiMessage::noteOff (channel, held[(size_t) note] - 1), meta.samplePosition);
            else
                ++strip.heldCount;
            held[(size_t) note] = (juce::int16) (sent + 1);
            int shaped = velocity;
            const float v = (float) velocity / 127.0f;
            if (strip.velCurve == 1)      shaped = juce::roundToInt (std::sqrt (v) * 127.0f);
            else if (strip.velCurve == 2) shaped = juce::roundToInt (v * v * 127.0f);
            else if (strip.velCurve == 3) shaped = 100;
            out.addEvent (juce::MidiMessage::noteOn (channel, sent, (juce::uint8) juce::jlimit (1, 127, shaped)), meta.samplePosition);
        }
        else if (m.isNoteOff())
        {
            // a nota desligada segue a que foi ligada, mesmo que a transposição tenha mudado
            const int note = m.getNoteNumber();
            if (held[(size_t) note] == 0) continue;
            out.addEvent (juce::MidiMessage::noteOff (channel, held[(size_t) note] - 1), meta.samplePosition);
            held[(size_t) note] = 0;
            --strip.heldCount;
        }
        else if (m.isController() && m.getControllerNumber() == 64)
        {
            if (strip.sustain && (mode != Mode::ringing || m.getControllerValue() < 64))
                out.addEvent (m, meta.samplePosition);
        }
        else if ((! strip.useMod && m.isController() && m.getControllerNumber() == 1)
                 || (! strip.useBend && m.isPitchWheel()))
            continue;
        else if (mode != Mode::ringing)
            out.addEvent (m, meta.samplePosition);
        else if (m.isAftertouch() || m.isChannelPressure())
            out.addEvent (m, meta.samplePosition);
    }
}

void Engine::runChain (Strip& strip, juce::AudioBuffer<float>& work, int n)
{
    for (auto& slotPtr : strip.slots)
    {
        auto& slot = *slotPtr;
        if (slot.plugin == nullptr) continue;
        auto& plugin = *slot.plugin;
        const bool isInstrumentSlot = ! strip.isAudio && ! strip.isAux && &slotPtr == &strip.slots.front();
        if (slot.bypass && ! isInstrumentSlot) continue;

        const int channels = slot.scratch.getNumChannels();
        juce::AudioBuffer<float> io (slot.scratch.getArrayOfWritePointers(), channels, n);
        io.clear();
        const int ins = plugin.getTotalNumInputChannels(), outs = plugin.getTotalNumOutputChannels();
        if (ins == 1)
        {
            io.addFrom (0, 0, work, 0, 0, n, 0.5f);
            io.addFrom (0, 0, work, 1, 0, n, 0.5f);
        }
        else
            for (int ch = 0; ch < juce::jmin (2, ins); ++ch)
                io.copyFrom (ch, 0, work, ch, 0, n);

        strip.slotMidi.clear();
        strip.slotMidi.addEvents (strip.midi, 0, n, 0);
        {
            const juce::ScopedLock callbackLock (plugin.getCallbackLock());
            if (plugin.isSuspended()) continue;
            plugin.processBlock (io, strip.slotMidi);
        }

        if (slot.bypass) { work.clear(); continue; }   // instrumento em bypass: silêncio
        if (outs <= 0) continue;                        // efeito só de MIDI: mantém o áudio
        work.copyFrom (0, 0, io, 0, 0, n);
        work.copyFrom (1, 0, io, outs > 1 ? 1 : 0, 0, n);
    }
}

float Engine::finishStrip (Strip& strip, juce::AudioBuffer<float>& work, int n, bool audible)
{
    strip.eq.process (work.getWritePointer (0), work.getWritePointer (1), n, rate);
    const float gain = audible ? juce::Decibels::decibelsToGain (strip.gainDb.load(), -60.0f) : 0.0f;
    const float pan = strip.pan;
    work.applyGain (0, 0, n, gain * juce::jmin (1.0f, 1.0f - pan));
    work.applyGain (1, 0, n, gain * juce::jmin (1.0f, 1.0f + pan));

    const float peak = work.getMagnitude (0, n);
    strip.peak = juce::jmax (std::isfinite (peak) ? peak : 0.0f, strip.peak.load() * 0.93f);

    route::add (strip.output, work.getReadPointer (0), work.getReadPointer (1), n, 1.0f, mix, direct);
    if (! strip.isAux)
        for (int a = 0; a < numAux; ++a)
            if (const float amount = strip.auxSend[(size_t) a]; amount > 0.0f)
                for (int ch = 0; ch < 2; ++ch)
                    auxBus[(size_t) a].addFrom (ch, 0, work, ch, 0, n, amount);
    return peak;
}

float Engine::processPatch (Patch& patch, Mode mode, const float* const* input, int numIn, int offset,
                            int n, const juce::MidiBuffer& midi)
{
    bool anySolo = false;
    for (auto& strip : patch.strips)
        anySolo = anySolo || strip->solo;

    // Grade de tempo do arpejador e do piano roll: a música do modo VS, quando toca com batidas; senão o metrônomo.
    double gridStart = beatPosition, gridPerSample = bpm.load() / 60.0 / rate;
    bool gridSong = false;
    if (multitrack.followsBeats())
    {
        const double seconds = multitrack.getPosition();
        const double a = multitrack.beatsAt (seconds), b = multitrack.beatsAt (seconds + n / rate);
        if (a >= 0.0 && b > a) { gridStart = a; gridPerSample = (b - a) / n; gridSong = true; }
    }

    float patchPeak = 0.0f;
    for (auto& stripPtr : patch.strips)
    {
        auto& strip = *stripPtr;
        {
            const int shift = mode == Mode::global ? 0 : patch.transpose.load() + patch.keyShift();
            const bool arpWanted = strip.arpSettings.on && mode != Mode::ringing && ! patch.cutting;
            if (arpWanted || strip.arp.busy())
            {
                strip.arp.process (midi, strip.arpMidi, n, gridStart, gridPerSample, arpWanted, strip.arpSettings,
                                   strip.keyLow, strip.keyHigh, strip.velLow, strip.velHigh, strip.midiChannel.load());
                routeMidi (strip, mode, shift, strip.arpMidi, strip.midi, arpWanted);
            }
            else
                routeMidi (strip, mode, shift, midi, strip.midi);
        }
        {
            const bool play = mode != Mode::ringing && ! patch.cutting;
            auto& seq = strip.seq;
            if ((play && seq.running.load()) || seq.active())
            {
                strip.seqMidi.clear();
                const bool silent = seq.muted.load() || (seqSoloing && ! seq.solo.load());
                seq.process (strip.seqMidi, n, gridStart, gridPerSample, juce::jmax (1, strip.midiChannel.load()),
                             gridSong, play, silent);
                if (! strip.seqMidi.isEmpty())
                {
                    routeMidi (strip, mode, 0, strip.seqMidi, strip.seqRouted, true);
                    strip.midi.addEvents (strip.seqRouted, 0, n, 0);
                }
            }
            if (play)
            {
                // grava o que se ouve: depois do arpejador e com a transposição do patch
                const bool arp = strip.arpSettings.on;
                const int shift = mode == Mode::global ? 0 : patch.transpose.load() + patch.keyShift();
                seq.capture (arp ? strip.arpMidi : midi, n, gridStart, gridPerSample, shift,
                             arp ? 0 : strip.keyLow.load(), arp ? 127 : strip.keyHigh.load(),
                             arp ? 1 : strip.velLow.load(), arp ? 127 : strip.velHigh.load(), strip.midiChannel.load());
            }
        }
        if (const int preview = strip.previewNote.exchange (-1); preview >= 0 && mode != Mode::ringing)
        {
            if (strip.previewHeld >= 0) strip.midi.addEvent (juce::MidiMessage::noteOff (1, strip.previewHeld), 0);
            strip.midi.addEvent (juce::MidiMessage::noteOn (1, preview, (juce::uint8) 100), 0);
            strip.previewHeld = preview;
            strip.previewSamples = (int) (rate * 0.4);
        }
        else if (strip.previewHeld >= 0 && (strip.previewSamples -= n) <= 0)
        {
            strip.midi.addEvent (juce::MidiMessage::noteOff (1, strip.previewHeld), 0);
            strip.previewHeld = -1;
        }
        if (patch.cutting)
        {
            releaseAll (strip, strip.midi);
            for (int c = 1; c <= 16; ++c)
            {
                strip.midi.addEvent (juce::MidiMessage::controllerEvent (c, 64, 0), 0);
                strip.midi.addEvent (juce::MidiMessage::allSoundOff (c), 0);
            }
        }

        float* data[2] { stripBuffer.getWritePointer (0), stripBuffer.getWritePointer (1) };
        juce::AudioBuffer<float> work (data, 2, n);
        work.clear();

        if (strip.isAudio && mode != Mode::ringing)
        {
            const int first = strip.audioInput;
            if (first >= 0 && first < numIn && input[first] != nullptr)
            {
                work.copyFrom (0, 0, input[first] + offset, n);
                const bool stereo = strip.audioStereo && first + 1 < numIn && input[first + 1] != nullptr;
                work.copyFrom (1, 0, input[stereo ? first + 1 : first] + offset, n);
            }
        }

        runChain (strip, work, n);
        const bool audible = ! patch.cutting && ! strip.mute && (! anySolo || strip.solo);
        patchPeak = juce::jmax (patchPeak, finishStrip (strip, work, n, audible));
    }
    return patchPeak;
}
} // namespace cl
