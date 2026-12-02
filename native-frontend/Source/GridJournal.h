#pragma once
#include "DeckTimeline.h"
namespace syzygy {
bool validGridPatch(const juce::var&);
bool validGridFact(const juce::var&);
bool gridFitsLoad(const juce::var&,const juce::var&);
// Edits describe an affine shift of the immutable prepared variable grid, or
// a constant grid. No waveform/beat arrays travel on the interactive path.
class GridJournal {
    struct Bank {juce::String peer;juce::int64 seq=0;std::map<juce::String,juce::var> authors;};
    struct Deck {std::map<juce::String,Bank> banks;std::map<juce::String,juce::int64> known;};
    std::array<Deck,4> decks;size_t count=0;
public:
    enum class Result{invalid,duplicate,retained,full};
    void observeLoad(const juce::var&);
    Result ingest(const juce::var&);
    juce::var winner(const juce::var& load,bool variableAvailable=true)const;
    juce::Array<juce::var> snapshot()const;
    void clear(){decks={};count=0;}
};
}
