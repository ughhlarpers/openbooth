#pragma once
#include "DeckTimeline.h"
namespace syzygy {
bool validCueFact(const juce::var&);
bool cueFitsLoad(const juce::var& load,const juce::var& fact);
// Each slot retains the latest sequence from every editor, including deletions.
// Slot -1 is the main transport cue; slots 0..7 are the hot cues.
// Slots 8..11 are preview-only suggestions authored by the load owner.
// A load's prepared bank is the initial candidate; edits never rewrite it on disk.
class CueJournal {
    struct Bank {juce::String loadPeer;juce::int64 loadSeq=0;std::array<std::map<juce::String,juce::var>,13> slots;};
    struct Deck {uint64_t version=0;std::map<juce::String,Bank> banks;std::map<juce::String,juce::int64> knownLoads;};
    std::array<Deck,4> decks;
    size_t factCount=0;
public:
    enum class Result{invalid,duplicate,retained,full};
    void observeLoad(const juce::var&);
    Result ingest(const juce::var&);
    uint64_t revision(int deck)const{return deck>=0&&deck<4?decks[static_cast<size_t>(deck)].version:0;}
    juce::var winner(const juce::var& load,int slot)const;
    juce::Array<juce::var> snapshot()const;
    void clear(){decks={};factCount=0;}
};
}
