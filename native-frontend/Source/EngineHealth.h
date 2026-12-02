#pragma once
#include "EngineFileHost.h"
#include <array>
namespace syzygy {
// Fixed-size observations from the IPC reader, never an audio-thread filter.
// Reset by a new engine instance; no event history or track data is retained.
struct EngineHealth {
    uint64_t lostTimeEvents=0,starvationEvents=0,stretchSteps=0,studioTransitions=0;
    double maximumLostMs=0,maximumStarvedMs=0,maximumStretchStepMs=0;
    std::array<bool,4> studioKnown{},studioOn{};
    std::array<double,4> studioRate{};
    static bool number(const juce::var& v){return (v.isInt()||v.isInt64()||v.isDouble())&&std::isfinite(static_cast<double>(v));}
    bool observe(const juce::var& m){
        if(m["t"].toString()!="deck"||!number(m["deck"]))return false;
        const double deck=m["deck"];if(deck<0||deck>3||deck!=std::floor(deck))return false;
        const auto index=static_cast<size_t>(deck);const auto kind=m["r"].toString();
        if(kind=="studio"){
            if(!m["on"].isBool()||!number(m["rate"])||std::abs(static_cast<double>(m["rate"]))>64)return false;
            ++studioTransitions;studioKnown[index]=true;studioOn[index]=m["on"];studioRate[index]=m["rate"];return true;
        }
        if(kind!="lost"&&kind!="starved"&&kind!="studiostep")return false;
        if(!number(m["ms"]))return false;const double ms=m["ms"];
        if(std::abs(ms)>60000||(kind!="studiostep"&&ms<0))return false;
        if(kind=="lost"){++lostTimeEvents;maximumLostMs=std::max(maximumLostMs,ms);}
        else if(kind=="starved"){++starvationEvents;maximumStarvedMs=std::max(maximumStarvedMs,ms);}
        else{++stretchSteps;maximumStretchStepMs=std::max(maximumStretchStepMs,std::abs(ms));}return true;
    }
    juce::var report()const{
        juce::Array<juce::var> decks;for(size_t i=0;i<4;++i)decks.add(object({{"studioActive",studioKnown[i]?juce::var(studioOn[i]):juce::var{}},{"studioRate",studioKnown[i]?juce::var(studioRate[i]):juce::var{}}}));
        return object({{"lostTimeEvents",static_cast<juce::int64>(lostTimeEvents)},{"starvationEvents",static_cast<juce::int64>(starvationEvents)},{"stretchSteps",static_cast<juce::int64>(stretchSteps)},{"studioTransitions",static_cast<juce::int64>(studioTransitions)},{"maximumLostMs",maximumLostMs},{"maximumStarvedMs",maximumStarvedMs},{"maximumStretchStepMs",maximumStretchStepMs},{"decks",decks},{"scope","Native reports since audio start; zero reports do not prove glitch-free output. Stretch adjustments are not measured latency."}});
    }
};
}
