#pragma once
// Instrumentos e efeitos internos do Classic Live (usados quando não há plug-ins).
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

namespace cl
{
inline juce::String U (const char* utf8) { return juce::String::fromUTF8 (utf8); }

class BuiltIn : public juce::AudioPluginInstance
{
public:
    BuiltIn (juce::String id, bool instrument)
        : juce::AudioPluginInstance (instrument
              ? BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo(), true)
              : BusesProperties().withInput ("In", juce::AudioChannelSet::stereo(), true)
                                 .withOutput ("Out", juce::AudioChannelSet::stereo(), true)),
          identifier (std::move (id)), isInstrument (instrument) {}

    static juce::PluginDescription describe (const juce::String& id)
    {
        juce::PluginDescription d;
        d.name = d.descriptiveName = id;
        d.pluginFormatName = "Internal";
        d.fileOrIdentifier = id;
        d.manufacturerName = "Classic";
        d.isInstrument = id == "Classic Keys";
        d.numOutputChannels = 2;
        d.numInputChannels = d.isInstrument ? 0 : 2;
        return d;
    }

    void fillInPluginDescription (juce::PluginDescription& d) const override { d = describe (identifier); }
    const juce::String getName() const override { return identifier; }
    bool acceptsMidi() const override { return isInstrument; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor (*this); }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void releaseResources() override {}

    void getStateInformation (juce::MemoryBlock& block) override
    {
        juce::XmlElement xml ("state");
        for (auto* p : getParameters())
            if (auto* withID = dynamic_cast<juce::AudioProcessorParameterWithID*> (p))
                xml.setAttribute (withID->paramID, (double) p->getValue());
        copyXmlToBinary (xml, block);
    }

    void setStateInformation (const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary (data, size))
            for (auto* p : getParameters())
                if (auto* withID = dynamic_cast<juce::AudioProcessorParameterWithID*> (p))
                    if (xml->hasAttribute (withID->paramID))
                        p->setValueNotifyingHost ((float) xml->getDoubleAttribute (withID->paramID));
    }

protected:
    juce::AudioParameterFloat* addFloat (const char* id, const char* name, float lo, float hi, float def, float skew = 1.0f)
    {
        auto* p = new juce::AudioParameterFloat (juce::ParameterID { id, 1 }, U (name),
                                                 juce::NormalisableRange<float> (lo, hi, 0.0f, skew), def,
                     juce::AudioParameterFloatAttributes().withStringFromValueFunction (
                         [hi] (float v, int) { return juce::String (v, hi > 100.0f ? 0 : 2); }));
        addHostedParameter (std::unique_ptr<juce::AudioParameterFloat> (p));
        return p;
    }

    const juce::String identifier;
    const bool isInstrument;
};

//==============================================================================
class ClassicKeys : public BuiltIn
{
public:
    ClassicKeys() : BuiltIn ("Classic Keys", true)
    {
        sound = new juce::AudioParameterChoice (juce::ParameterID { "sound", 1 }, "Timbre",
                    juce::StringArray { U ("Piano elétrico"), U ("Órgão"), "Pad", "Synth Lead", "Baixo" }, 0);
        addHostedParameter (std::unique_ptr<juce::AudioParameterChoice> (sound));
        cutoff  = addFloat ("cutoff", "Brilho", 100.0f, 18000.0f, 9000.0f, 0.35f);
        attack  = addFloat ("attack", "Ataque (s)", 0.001f, 3.0f, 0.004f, 0.35f);
        release = addFloat ("release", "Release (s)", 0.01f, 6.0f, 0.35f, 0.4f);
        level   = addFloat ("level", "Volume", 0.0f, 1.0f, 0.7f);
    }

    void prepareToPlay (double sr, int) override
    {
        rate = sr;
        for (auto& v : voices) v = {};
        filter[0] = filter[1] = 0.0f;
        pedal = false;
        bend = 1.0;
        mod = 0.0f;
    }

    void reset() override { prepareToPlay (rate, 0); }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        buffer.clear();
        int pos = 0;
        for (const auto meta : midi)
        {
            render (buffer, pos, meta.samplePosition - pos);
            pos = juce::jlimit (0, buffer.getNumSamples(), meta.samplePosition);
            handle (meta.getMessage());
        }
        render (buffer, pos, buffer.getNumSamples() - pos);
    }
    using juce::AudioProcessor::processBlock;

private:
    struct Voice
    {
        int note = -1;
        bool held = false, sustained = false;
        double phase = 0, phase2 = 0, inc = 0;
        float env = 0, vel = 0, strike = 0;
        int stage = 0; // 0 livre, 1 ataque, 2 sustentando, 3 release
        juce::uint32 age = 0;
    };

    void handle (const juce::MidiMessage& m)
    {
        if (m.isNoteOn())
        {
            Voice* target = nullptr;
            for (auto& v : voices)
                if (v.stage == 0) { target = &v; break; }
            if (target == nullptr)
                for (auto& v : voices)
                    if (target == nullptr || v.age < target->age) target = &v;
            const float keepEnv = target->env;
            *target = {};
            target->env = keepEnv * 0.5f;
            target->note = m.getNoteNumber();
            target->held = true;
            target->vel = m.getFloatVelocity();
            target->inc = juce::MidiMessage::getMidiNoteInHertz (target->note) / rate;
            target->strike = 1.0f;
            target->stage = 1;
            target->age = ++counter;
        }
        else if (m.isNoteOff())
        {
            for (auto& v : voices)
                if (v.note == m.getNoteNumber() && v.held)
                {
                    v.held = false;
                    if (pedal) v.sustained = true; else v.stage = 3;
                }
        }
        else if (m.isSustainPedalOn()) pedal = true;
        else if (m.isSustainPedalOff())
        {
            pedal = false;
            for (auto& v : voices)
                if (v.sustained) { v.sustained = false; v.stage = 3; }
        }
        else if (m.isPitchWheel()) bend = std::pow (2.0, (m.getPitchWheelValue() - 8192) / 8192.0 * 2.0 / 12.0);
        else if (m.isController() && m.getControllerNumber() == 1) mod = m.getControllerValue() / 127.0f;
        else if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            pedal = false;
            for (auto& v : voices) { if (m.isAllSoundOff()) v = {}; else if (v.stage != 0) { v.held = false; v.stage = 3; } }
        }
    }

    void render (juce::AudioBuffer<float>& buffer, int start, int num)
    {
        if (num <= 0) return;
        const int type = sound->getIndex();
        const float att = 1.0f / (float) (attack->get() * rate);
        const float rel = std::exp (-6.9f / (float) (release->get() * rate));
        const float pianoDecay = std::exp (-1.0f / (float) (2.5 * rate));
        const float strikeDecay = std::exp (-1.0f / (float) (0.35 * rate));
        const float coef = 1.0f - std::exp (-juce::MathConstants<float>::twoPi * juce::jmin (cutoff->get(), (float) rate * 0.45f) / (float) rate);
        const float gain = level->get() * 0.28f;
        auto* left = buffer.getWritePointer (0);
        auto* right = buffer.getWritePointer (buffer.getNumChannels() > 1 ? 1 : 0);
        const auto tau = juce::MathConstants<double>::twoPi;

        for (int i = start; i < start + num; ++i)
        {
            lfo += 5.5 / rate;
            if (lfo >= 1.0) lfo -= 1.0;
            const double vibrato = 1.0 + std::sin (lfo * tau) * 0.006 * mod;
            float l = 0, r = 0;
            for (auto& v : voices)
            {
                if (v.stage == 0) continue;
                if (v.stage == 1) { v.env += att; if (v.env >= 1.0f) { v.env = 1.0f; v.stage = 2; } }
                else if (v.stage == 2 && type == 0) v.env *= pianoDecay;
                else if (v.stage == 3) { v.env *= rel; }
                if (v.stage != 1 && v.env < 0.0004f) { v = {}; continue; }

                const double step = v.inc * bend * vibrato;
                v.phase += step;         if (v.phase >= 1.0) v.phase -= 1.0;
                v.phase2 += step * 1.004; if (v.phase2 >= 1.0) v.phase2 -= 1.0;
                const double a = v.phase * tau;
                float sl = 0, sr = 0;
                switch (type)
                {
                    case 0: // FM suave, estilo piano elétrico
                        sl = (float) std::sin (a + std::sin (a) * (0.3 + 2.2 * v.strike * v.vel));
                        sr = sl;
                        v.strike *= strikeDecay;
                        break;
                    case 1: // órgão aditivo
                        sl = (float) (std::sin (a) + 0.7 * std::sin (2 * a) + 0.45 * std::sin (3 * a) + 0.3 * std::sin (4 * a)) * 0.45f;
                        sr = sl;
                        break;
                    case 2: // pad com duas serras desafinadas
                        sl = (float) (2.0 * v.phase - 1.0) * 0.6f;
                        sr = (float) (2.0 * v.phase2 - 1.0) * 0.6f;
                        break;
                    case 3: // lead quadrado
                        sl = (v.phase < 0.5 ? 0.45f : -0.45f) + (float) (2.0 * v.phase2 - 1.0) * 0.3f;
                        sr = sl;
                        break;
                    default: // baixo
                        sl = (float) (std::sin (a) * 1.1 + (2.0 * v.phase - 1.0) * 0.35);
                        sr = sl;
                        break;
                }
                const float amp = v.env * (type == 1 ? 0.8f : 0.25f + 0.75f * v.vel);
                l += sl * amp;
                r += sr * amp;
            }
            filter[0] += coef * (l - filter[0]);
            filter[1] += coef * (r - filter[1]);
            left[i] = filter[0] * gain;
            right[i] = filter[1] * gain;
        }
    }

    juce::AudioParameterChoice* sound;
    juce::AudioParameterFloat *cutoff, *attack, *release, *level;
    std::array<Voice, 32> voices;
    double rate = 44100.0, bend = 1.0, lfo = 0.0;
    float filter[2] { 0, 0 }, mod = 0;
    bool pedal = false;
    juce::uint32 counter = 0;
};

//==============================================================================
class ClassicDelay : public BuiltIn
{
public:
    ClassicDelay() : BuiltIn ("Classic Delay", false)
    {
        time     = addFloat ("time", "Tempo (ms)", 40.0f, 1500.0f, 380.0f);
        feedback = addFloat ("feedback", "Repetições", 0.0f, 0.92f, 0.35f);
        mix      = addFloat ("mix", "Mix", 0.0f, 1.0f, 0.3f);
    }

    void prepareToPlay (double sr, int) override
    {
        rate = sr;
        line.setSize (2, (int) (sr * 1.6) + 8);
        line.clear();
        write = 0;
    }

    void reset() override { line.clear(); }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        const int size = line.getNumSamples();
        if (size == 0) return;
        const int delay = juce::jlimit (1, size - 1, (int) (time->get() * 0.001 * rate));
        const float fb = feedback->get(), wet = mix->get();
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const int read = (write - delay + size) % size;
            for (int ch = 0; ch < juce::jmin (2, buffer.getNumChannels()); ++ch)
            {
                const float in = buffer.getSample (ch, i), out = line.getSample (ch, read);
                line.setSample (ch, write, in + out * fb);
                buffer.setSample (ch, i, in + out * wet);
            }
            write = (write + 1) % size;
        }
    }
    using juce::AudioProcessor::processBlock;

private:
    juce::AudioParameterFloat *time, *feedback, *mix;
    juce::AudioBuffer<float> line;
    double rate = 44100.0;
    int write = 0;
};

//==============================================================================
class ClassicReverb : public BuiltIn
{
public:
    ClassicReverb() : BuiltIn ("Classic Reverb", false)
    {
        size = addFloat ("size", "Tamanho", 0.0f, 1.0f, 0.6f);
        damp = addFloat ("damp", "Abafamento", 0.0f, 1.0f, 0.4f);
        mix  = addFloat ("mix", "Mix", 0.0f, 1.0f, 0.3f);
    }

    void prepareToPlay (double sr, int) override { reverb.setSampleRate (sr); reverb.reset(); }
    void reset() override { reverb.reset(); }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        juce::Reverb::Parameters p;
        p.roomSize = size->get();
        p.damping = damp->get();
        p.wetLevel = mix->get() * 0.5f;
        p.dryLevel = 0.5f;
        reverb.setParameters (p);
        if (buffer.getNumChannels() > 1)
            reverb.processStereo (buffer.getWritePointer (0), buffer.getWritePointer (1), buffer.getNumSamples());
        else
            reverb.processMono (buffer.getWritePointer (0), buffer.getNumSamples());
    }
    using juce::AudioProcessor::processBlock;

private:
    juce::AudioParameterFloat *size, *damp, *mix;
    juce::Reverb reverb;
};

inline std::unique_ptr<juce::AudioPluginInstance> createBuiltIn (const juce::String& id)
{
    if (id == "Classic Keys")   return std::make_unique<ClassicKeys>();
    if (id == "Classic Delay")  return std::make_unique<ClassicDelay>();
    if (id == "Classic Reverb") return std::make_unique<ClassicReverb>();
    return nullptr;
}
} // namespace cl
