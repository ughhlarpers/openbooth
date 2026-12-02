#pragma once
#include "ControlJournal.h"
#include <array>

namespace syzygy {
// A file hash identifies audio; a load stamp identifies this particular use of
// that file on one deck. Reloading the same file must invalidate old actions.
bool validDeckFact(const juce::var&);
bool validTransportPlan(const juce::var&);
bool sameLoad(const juce::var& load,const juce::var& transport);
juce::var defaultLoopState(double beats=4);
bool validLoopState(const juce::var&);
double foldLoopPosition(double pos,double rate,const juce::var& state);
class DeckTimeline {
    struct History {std::map<juce::int64,juce::var> rows;juce::int64 retiredThrough=0;};
    struct Bank {juce::String peer;juce::int64 seq=0;std::map<juce::String,History> transports,loops;std::map<juce::String,juce::var> retirements;};
    struct Deck {
        std::map<juce::String,juce::var> loads;
        std::map<juce::String,Bank> banks;
        uint64_t version=0;
    };
    std::array<Deck,4> decks;
    size_t records=0;
    double evaluationTime=-std::numeric_limits<double>::infinity();
    juce::var resolve(int deck,bool loop,double at)const;
    juce::Array<juce::var> plan(int deck,bool loop,double now)const;
public:
    enum class Result { invalid,duplicate,retained,changed };
    Result ingest(const juce::var&);
    Result ingestTransportPlan(const juce::var&);
    juce::var load(int deck)const;
    juce::var transport(int deck)const;
    juce::var loop(int deck)const;
    juce::var transportAt(int deck,double at)const{return resolve(deck,false,at);}
    juce::var loopAt(int deck,double at)const{return resolve(deck,true,at);}
    juce::Array<juce::var> transportPlan(int deck,double now)const{return plan(deck,false,now);}
    juce::Array<juce::var> loopPlan(int deck,double now)const{return plan(deck,true,now);}
    juce::Array<juce::var> pendingRetirements(int deck,double now)const;
    uint64_t revision(int deck)const{return deck>=0&&deck<4?decks[static_cast<size_t>(deck)].version:0;}
    void advance(double now);
    juce::Array<juce::var> snapshot()const;
    void clear();
};
// Unlike mixer controls, transport retains its original mapped timestamp even
// when it arrives late. The engine uses that anchor to advance the timeline.
// Local manual launch alone gets the immediate flag; remote/future launches
// retain the scheduler. No recording/capture timestamps enter this mapping.
juce::var nativeTransport(const juce::var& event,const juce::String& self,
                          double localAtMs,double localNowMs,juce::int64 engineNowNs);
}
