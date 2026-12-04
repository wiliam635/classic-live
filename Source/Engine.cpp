#include "Engine.h"

namespace cl
{
Engine::Engine() : concert (std::make_unique<Concert>())
{
    bendValue.fill (8192);
    collector.reset (rate);
    prepare (rate, maxBlock);
}

Engine::~Engine() { masterReference.clear(); }

void Engine::prepare (double sr, int block)
{
    const juce::ScopedLock sl (lock);
    rate = sr > 0 ? sr : 44100.0;
    maxBlock = juce::jmax (32, block);
    mix.setSize (2, maxBlock);
    reverbBus.setSize (2, maxBlock);
    stripBuffer.setSize (2, maxBlock);
    reverb.setSampleRate (rate);
    reverb.reset();
    collector.reset (rate);
    chunkMidi.ensureSize (4096);
    liveMidi.ensureSize (4096);

    auto patches = concert->allPatches();
    patches.push_back (concert->global.get());
    for (auto* patch : patches)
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
        old = std::move (concert);
        concert = std::move (next);
        reverb.reset();
    }
    setMappedControllers (concert->ccMap);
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
    }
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

void Engine::setMappedControllers (const std::map<juce::String, int>& map)
{
    for (auto& m : mapped) m = false;
    for (auto& entry : map)
        if (entry.second >= 0 && entry.second < 128)
            mapped[(size_t) entry.second] = true;
}

void Engine::insertSlot (Strip& strip, int index, std::unique_ptr<Slot> slot)
{
    prepareSlot (*slot);
    const juce::ScopedLock sl (lock);
    index = juce::jlimit (0, (int) strip.slots.size(), index);
    auto patches = concert->allPatches();
    patches.push_back (concert->global.get());
    for (auto* patch : patches)
        for (int s = 0; s < (int) patch->strips.size(); ++s)
            if (patch->strips[(size_t) s].get() == &strip)
                for (auto& k : patch->knobs)
                    if (k.strip == s && k.slot >= index)
                        ++k.slot;
    strip.slots.insert (strip.slots.begin() + index, std::move (slot));
}

void Engine::removeSlot (Patch& patch, Strip& strip, int index)
{
    std::unique_ptr<Slot> removed;
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (index, (int) strip.slots.size())) return;
        removed = std::move (strip.slots[(size_t) index]);
        strip.slots.erase (strip.slots.begin() + index);
        for (int s = 0; s < (int) patch.strips.size(); ++s)
        {
            if (patch.strips[(size_t) s].get() != &strip) continue;
            for (auto& k : patch.knobs)
            {
                if (k.strip != s) continue;
                if (k.slot == index) k = {};
                else if (k.slot > index) --k.slot;
            }
        }
    }
}

std::unique_ptr<Strip> Engine::removeStrip (Patch& patch, int index)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (index, (int) patch.strips.size())) return {};
    auto removed = std::move (patch.strips[(size_t) index]);
    patch.strips.erase (patch.strips.begin() + index);
    for (auto& k : patch.knobs)
    {
        if (k.strip == index) k = {};
        else if (k.strip > index) --k.strip;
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
    liveMidi.clear();
    collector.removeNextBlockOfMessages (liveMidi, numSamples);
    process (input, numIn, output, numOut, numSamples, liveMidi);
}

juce::Optional<juce::AudioPlayHead::PositionInfo> Engine::getPosition() const
{
    PositionInfo info;
    info.setBpm (bpm.load());
    info.setTimeSignature (TimeSignature { 4, 4 });
    info.setTimeInSamples (samplePosition);
    info.setTimeInSeconds ((double) samplePosition / rate);
    info.setPpqPosition (beatPosition);
    info.setPpqPositionOfLastBarStart (std::floor (beatPosition / 4.0) * 4.0);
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
    }
}

void Engine::processBlockChunk (const float* const* input, int numIn, int offset, int n,
                                const juce::MidiBuffer& midi)
{
    mix.clear();
    reverbBus.clear();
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
    if (doPanic)
    {
        if (current != nullptr) silence (*current);
        for (auto& r : ringing)
            if (r != nullptr) { silence (*r); r = nullptr; }
        silence (*concert->global);
        reverb.reset();
    }

    if (current != nullptr)
        processPatch (*current, Mode::active, input, numIn, offset, n, midi);
    processPatch (*concert->global, Mode::global, input, numIn, offset, n, midi);
    sendControllerState = false;

    for (auto& r : ringing)
    {
        if (r == nullptr) continue;
        const float peak = processPatch (*r, Mode::ringing, input, numIn, offset, n, midi);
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

    // reverb de envio do concerto
    juce::Reverb::Parameters params;
    params.roomSize = concert->reverbSize;
    params.damping = concert->reverbDamp;
    params.wetLevel = concert->reverbLevel * 0.35f;
    params.dryLevel = 0.0f;
    reverb.setParameters (params);
    reverb.processStereo (reverbBus.getWritePointer (0), reverbBus.getWritePointer (1), n);
    for (int ch = 0; ch < 2; ++ch)
        mix.addFrom (ch, 0, reverbBus, ch, 0, n);

    mix.applyGain (0, n, juce::Decibels::decibelsToGain (concert->masterDb.load(), -60.0f));

    // metrônomo e posição do transporte
    const double beatsPerSample = bpm.load() / 60.0 / rate;
    for (int i = 0; i < n; ++i)
    {
        const double next = beatPosition + beatsPerSample;
        if (metronome && std::floor (next) != std::floor (beatPosition))
        {
            clickEnv = 0.4f;
            clickFreq = ((juce::int64) std::floor (next)) % 4 == 0 ? 1760.0f : 1175.0f;
            clickPhase = 0;
        }
        beatPosition = next;
        if (clickEnv > 0.0005f)
        {
            clickPhase += clickFreq / rate;
            const float s = (float) std::sin (clickPhase * juce::MathConstants<double>::twoPi) * clickEnv;
            mix.addSample (0, i, s);
            mix.addSample (1, i, s);
            clickEnv *= 0.997f;
        }
    }
    samplePosition += n;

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

void Engine::routeMidi (Strip& strip, Mode mode, const juce::MidiBuffer& in, juce::MidiBuffer& out)
{
    out.clear();
    const int wanted = strip.midiChannel;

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
            if (note < strip.keyLow || note > strip.keyHigh || velocity < strip.velLow || velocity > strip.velHigh) continue;
            const int sent = note + strip.transpose;
            if (sent < 0 || sent > 127) continue;
            if (held[(size_t) note] != 0)
                out.addEvent (juce::MidiMessage::noteOff (channel, held[(size_t) note] - 1), meta.samplePosition);
            else
                ++strip.heldCount;
            held[(size_t) note] = (juce::int16) (sent + 1);
            out.addEvent (juce::MidiMessage::noteOn (channel, sent, (juce::uint8) velocity), meta.samplePosition);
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
        else if (mode != Mode::ringing)
            out.addEvent (m, meta.samplePosition);
        else if (m.isAftertouch() || m.isChannelPressure())
            out.addEvent (m, meta.samplePosition);
    }
}

float Engine::processPatch (Patch& patch, Mode mode, const float* const* input, int numIn, int offset,
                            int n, const juce::MidiBuffer& midi)
{
    bool anySolo = false;
    for (auto& strip : patch.strips)
        anySolo = anySolo || strip->solo;

    float patchPeak = 0.0f;
    for (auto& stripPtr : patch.strips)
    {
        auto& strip = *stripPtr;
        routeMidi (strip, mode, midi, strip.midi);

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

        for (auto& slotPtr : strip.slots)
        {
            auto& slot = *slotPtr;
            if (slot.plugin == nullptr) continue;
            auto& plugin = *slot.plugin;
            const bool isInstrumentSlot = ! strip.isAudio && &slotPtr == &strip.slots.front();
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

        const bool audible = ! strip.mute && (! anySolo || strip.solo);
        const float gain = audible ? juce::Decibels::decibelsToGain (strip.gainDb.load(), -60.0f) : 0.0f;
        const float pan = strip.pan;
        work.applyGain (0, 0, n, gain * juce::jmin (1.0f, 1.0f - pan));
        work.applyGain (1, 0, n, gain * juce::jmin (1.0f, 1.0f + pan));

        const float peak = work.getMagnitude (0, n);
        strip.peak = juce::jmax (std::isfinite (peak) ? peak : 0.0f, strip.peak.load() * 0.93f);
        patchPeak = juce::jmax (patchPeak, peak);

        const float send = strip.send;
        for (int ch = 0; ch < 2; ++ch)
        {
            mix.addFrom (ch, 0, work, ch, 0, n);
            if (send > 0.0f)
                reverbBus.addFrom (ch, 0, work, ch, 0, n, send);
        }
    }
    return patchPeak;
}
} // namespace cl
