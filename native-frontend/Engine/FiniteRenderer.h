#pragma once
#include <juce_core/juce_core.h>

namespace syzygy {
// Synchronous finite rendering. Call from a worker, never the audio or UI thread.
void renderFiniteFile(const juce::File& config,const juce::File& output);
}
