#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>

namespace cl
{
inline juce::String U (const char* utf8) { return juce::String::fromUTF8 (utf8); }
}
