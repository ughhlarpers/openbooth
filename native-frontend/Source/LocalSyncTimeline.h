#pragma once
#include "SyncPolicy.h"
#include <cmath>
#include <limits>
#include <algorithm>
namespace syzygy {
// Four private, load-scoped anchor lines. Pending corrections have at most two
// stages and use the same policy/engine timestamps as shared performance.
class LocalSyncTimeline {
    struct Slot {uint64_t generation=0;bool valid=false,placed=false;SyncPlacement base;std::vector<SyncPlacement> plan;};
    std::array<Slot,4> slots;
    std::array<std::uint64_t,4> revisions{};
public:
    std::int64_t revision(int deck)const{const auto v=revisions.at(static_cast<size_t>(deck));return v<=static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())?static_cast<std::int64_t>(v):0;}
    void reset(int deck,uint64_t generation,double pos=0,double rate=1){auto& s=slots.at(static_cast<size_t>(deck));s={};s.valid=true;s.generation=generation;s.base={deck,0,pos,rate,false};++revisions.at(static_cast<size_t>(deck));}
    bool matches(int deck,uint64_t generation)const{const auto& s=slots.at(static_cast<size_t>(deck));return s.valid&&s.generation==generation;}
    bool hasPlacement(int deck)const{return slots.at(static_cast<size_t>(deck)).placed;}
    SyncPlacement at(int deck,double now)const{const auto& s=slots.at(static_cast<size_t>(deck));auto p=s.base;for(const auto& stage:s.plan)if(stage.at<=now)p=stage;return p;}
    std::optional<SyncPlacement> pending(int deck,double now)const{const auto& p=slots.at(static_cast<size_t>(deck)).plan;return !p.empty()&&p.back().at>now?std::optional<SyncPlacement>{p.back()}:std::nullopt;}
    bool schedule(int deck,uint64_t generation,const std::vector<SyncPlacement>& plan,double now){
        if(!matches(deck,generation)||plan.empty()||plan.size()>2||!std::isfinite(now))return false;
        double last=-std::numeric_limits<double>::infinity();for(const auto& p:plan)if(p.deck!=deck||!std::isfinite(p.at)||p.at<=last||!std::isfinite(p.position)||p.position<0||p.position>86400||!std::isfinite(p.rate)||p.rate==0||std::abs(p.rate)>8)return false;else last=p.at;
        auto& s=slots.at(static_cast<size_t>(deck));s.base=at(deck,now);s.plan=plan;s.placed=true;++revisions.at(static_cast<size_t>(deck));return true;
    }
    // Import a resolved shared timeline once when leaving. Ordinary Solo edits
    // still accept only a two-stage correction and retire the imported future.
    bool adopt(int deck,uint64_t generation,const SyncPlacement& base,const std::vector<SyncPlacement>& future){
        if(deck<0||deck>=4||base.deck!=deck||future.size()>1024)return false;
        const auto valid=[deck](const SyncPlacement& p){return p.deck==deck&&std::isfinite(p.at)&&std::isfinite(p.position)&&p.position>=0&&p.position<=86400&&std::isfinite(p.rate)&&p.rate!=0&&std::abs(p.rate)<=8;};
        if(!valid(base))return false;double last=base.at;for(const auto& p:future){if(!valid(p)||p.at<=last)return false;last=p.at;}
        auto& s=slots[static_cast<size_t>(deck)];s={};s.valid=s.placed=true;s.generation=generation;s.base=base;s.plan=future;++revisions.at(static_cast<size_t>(deck));return true;
    }
    double nominal(int deck,double now)const{const auto& s=slots.at(static_cast<size_t>(deck));return !s.plan.empty()&&s.plan.back().slide==2?s.plan.back().rate:at(deck,now).rate;}
    static double position(const SyncPlacement& p,double now){return p.position+(p.playing?std::max(0.,now-p.at)*.001*p.rate:0.);}
};
}
