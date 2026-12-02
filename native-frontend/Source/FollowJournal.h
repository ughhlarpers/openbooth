#pragma once
#include "DeckTimeline.h"
namespace syzygy {
bool validFollowFact(const juce::var&);
bool followFitsLoad(const juce::var&,const juce::var&);
// Requests survive delivery order and authority recovery without becoming
// audible transport themselves. The appropriate action author fulfils them.
class FollowJournal {
    struct Bank {juce::String peer;juce::int64 seq=0;std::map<juce::String,juce::var> authors;};
    struct Deck {std::map<juce::String,Bank> banks;std::map<juce::String,juce::int64> known;};
    std::array<Deck,4> decks;size_t count=0;
public:
    enum class Result {invalid,duplicate,retained,full};
    void observeLoad(const juce::var&);
    Result ingest(const juce::var&);
    juce::var winner(const juce::var& load,const std::function<bool(const juce::var&)>& usable={})const;
    juce::Array<juce::var> snapshot()const;
    bool empty()const{return count==0;}
    void clear(){decks={};count=0;}
};
}
