#pragma once
#include "DeckTimeline.h"
namespace syzygy {
bool validJogFact(const juce::var&);
bool jogFitsLoad(const juce::var& load,const juce::var& jog);
// A gesture is temporary input, not a replacement musical clock. The latest
// new touch wins; updates/releases from an older touch cannot steal it back.
class JogJournal {
    struct Bank {juce::String peer;juce::int64 seq=0;std::map<juce::String,juce::var> authors;};
    struct Deck {std::map<juce::String,juce::int64> loads;std::map<juce::String,Bank> banks;};
    std::array<Deck,4> decks;size_t records=0;
public:
    enum class Result {invalid,duplicate,retained};
    Result ingest(const juce::var&);
    void observeLoad(const juce::var&);
    juce::var winner(const juce::var& load,const juce::var& transport={})const;
    juce::Array<juce::var> snapshot()const;
    void clear();
};
}
