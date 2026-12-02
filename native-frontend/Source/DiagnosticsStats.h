#pragma once
#include "EngineFileHost.h"
#include <array>
#include <algorithm>
namespace syzygy {
inline juce::var diagnosticNumber(double x){return std::isfinite(x)?juce::var(x):juce::var{};}
class RecentNumbers {
    std::array<double,128> values{};size_t next=0,used=0;
public:
    uint64_t total=0;
    void clear(){next=used=0;total=0;}
    void add(double x){if(!std::isfinite(x)||x<0)return;values[next]=x;next=(next+1)%values.size();used=std::min(values.size(),used+1);++total;}
    juce::var report()const{auto sorted=values;std::sort(sorted.begin(),sorted.begin()+static_cast<ptrdiff_t>(used));return object({{"count",static_cast<juce::int64>(total)},{"recentCount",static_cast<int>(used)},{"p50",used?juce::var(sorted[(used-1)/2]):juce::var{}},{"p95",used?juce::var(sorted[static_cast<size_t>((used-1)*.95)]):juce::var{}},{"maximum",used?juce::var(sorted[used-1]):juce::var{}}});}
};
class WavePaintStats {
    struct Deck {bool moving=false,visible=false;double began=0,last=0;std::array<double,256> stamps{};size_t next=0,used=0;RecentNumbers intervals,paintDuration;};
    std::array<Deck,4> decks;
public:
    bool enabled=false;
    void reset(bool on){enabled=on;decks={};}
    void mode(size_t i,bool moving,bool visible,double now){if(!enabled)return;auto& d=decks.at(i);if(d.moving!=moving||d.visible!=visible){d={};d.moving=moving;d.visible=visible;d.began=now;}}
    void painted(size_t i,double now,double finished=-1){if(!enabled)return;auto& d=decks.at(i);if(!d.moving||!d.visible)return;if(finished>=now)d.paintDuration.add(finished-now);if(d.last>0)d.intervals.add(now-d.last);d.last=now;d.stamps[d.next]=now;d.next=(d.next+1)%d.stamps.size();d.used=std::min(d.stamps.size(),d.used+1);}
    juce::var report(double now)const{juce::Array<juce::var> rows;for(const auto& d:decks){int count=0;const auto elapsed=std::min(1000.,std::max(0.,now-d.began));for(size_t i=0;i<d.used;++i)if(d.stamps[i]>=now-elapsed)++count;rows.add(object({{"moving",d.moving},{"visible",d.visible},{"paintsPerSecond",d.moving&&d.visible&&elapsed>=250?juce::var(count*1000/elapsed):juce::var{}},{"intervalMs",d.intervals.report()},{"paintCallbackDurationMs",d.paintDuration.report()}}));}return object({{"method","Main waveform paint callbacks, not GPU presentation"},{"decks",rows}});}
};
}
