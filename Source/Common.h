#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>

namespace cl
{
inline juce::String U (const char* utf8) { return juce::String::fromUTF8 (utf8); }

// Nome de nota com a convenção dos teclados: C3 = 60.
inline juce::String noteLabel (int note)
{
    static const char* const names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return juce::String (names[note % 12]) + juce::String (note / 12 - 2);
}

inline juce::String keyName (int semitone)
{
    static const char* const names[] { "Dó", "Dó#", "Ré", "Mi♭", "Mi", "Fá", "Fá#", "Sol", "Lá♭", "Lá", "Si♭", "Si" };
    return U (names[((semitone % 12) + 12) % 12]);
}
}
