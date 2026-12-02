#pragma once
#include "ControlJournal.h"
#include <map>
namespace syzygy {
// Transient presence is deliberately separate from musical state, sequencing
// and snapshots. Only the latest bounded packet from a current member is kept.
class CursorPresence {
public:
    struct Frame {juce::String name,boot,target;juce::int64 sequence=0;double x=0,y=0,u=0,v=0,receivedAt=0;bool pressed=false,visible=false;};
    std::map<juce::String,Frame> frames;
    uint64_t revision=0;
    static bool valid(const juce::var& p){
        if(!p.isObject()||p["t"].toString()!="cursor"||!p["target"].isString()||p["target"].toString().length()>128||!p["pressed"].isBool())return false;
        for(const auto* field:{"x","y","u","v"}){const auto n=p[field];if(!eventNumber(n)||!std::isfinite(static_cast<double>(n))||static_cast<double>(n)<0||static_cast<double>(n)>1)return false;}
        const auto seq=p["seq"];return eventNumber(seq)&&std::isfinite(static_cast<double>(seq))&&static_cast<double>(seq)>=1&&static_cast<double>(seq)<=9007199254740991.&&std::floor(static_cast<double>(seq))==static_cast<double>(seq);
    }
    void members(const juce::StringArray& peers,const juce::var& names,const juce::var& boots){
        bool changed=false;for(auto it=frames.begin();it!=frames.end();)if(!peers.contains(it->first)){it=frames.erase(it);changed=true;}else ++it;
        for(const auto& peer:peers){const auto name=names[juce::Identifier(peer)].toString().substring(0,32).replaceCharacters("\r\n\t","   ");const auto boot=boots[juce::Identifier(peer)].toString().substring(0,32);auto& f=frames[peer];
            if(f.boot!=boot){f=Frame{};f.boot=boot;changed=true;}if(f.name!=name){f.name=name;changed=true;}}
        if(changed)++revision;
    }
    bool receive(const juce::String& from,const juce::var& packet,double now){
        auto it=frames.find(from);if(it==frames.end()||!valid(packet)||!std::isfinite(now))return false;auto& f=it->second;const auto seq=static_cast<juce::int64>(packet["seq"]);
        if(seq<=f.sequence)return false;
        // Coalesce high-rate traffic without retaining a backlog. Record the
        // high-water mark even if a packet is too early to draw.
        f.sequence=seq;if(f.visible&&now-f.receivedAt<25)return false;
        f.x=packet["x"];f.y=packet["y"];f.u=packet["u"];f.v=packet["v"];f.target=packet["target"].toString();f.pressed=packet["pressed"];f.receivedAt=now;f.visible=true;++revision;return true;
    }
    void clear(){if(!frames.empty()){frames.clear();++revision;}}
};
}
