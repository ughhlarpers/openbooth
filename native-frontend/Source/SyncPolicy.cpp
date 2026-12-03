#include "SyncPolicy.h"
#include "MusicalGrid.h"
#include <cmath>
#include <algorithm>
#include <limits>
namespace syzygy {
namespace {
bool usable(const SyncDeck& d){return d.loaded&&std::isfinite(d.bpm)&&d.bpm>0&&std::isfinite(d.rate)&&d.rate!=0;}
bool index(int i){return i>=0&&i<4;}
double phase(double beat){const double r=std::fmod(beat,1.);return std::fmod(r+1.,1.);}
double shortest(double offset){if(offset>.5)offset-=1;if(offset<-.5)offset+=1;return offset;}
}
double SyncPolicy::retime(double eventAt,double changeAt,double from,double to,double currentTime){return !(eventAt>changeAt)||!(from>0)||!(to>0)?eventAt:std::max(currentTime,changeAt+(eventAt-changeAt)*from/to);}
double SyncPolicy::quantizedAt(double candidate,double origin,double beatMs,LaunchQuantization mode){
    if(mode==LaunchQuantization::off||!std::isfinite(beatMs)||beatMs<=0)return candidate;
    const double beats=mode==LaunchQuantization::eighth?.125:mode==LaunchQuantization::quarter?.25:mode==LaunchQuantization::half?.5:mode==LaunchQuantization::beat?1:mode==LaunchQuantization::bar?4:16;
    const auto interval=beatMs*beats;
    return origin+std::ceil((candidate-origin)/interval)*interval;
}
std::optional<double> SyncPolicy::scheduleAt(LaunchQuantization mode,const Grid* grid,
                                             std::optional<SyncLoopBounds> loop)const{
    if(!std::isfinite(now)||!std::isfinite(horizon)||horizon<0)return {};
    const auto candidate=now+horizon;
    if(!std::isfinite(candidate))return {};
    // Without a usable master grid, retain the ordinary scheduling horizon.
    if(mode==LaunchQuantization::off||!index(master)||!usable(decks[static_cast<size_t>(master)]))return candidate;
    const auto& d=decks[static_cast<size_t>(master)];
    if(!std::isfinite(d.anchorSession)||!std::isfinite(d.anchorPosition)||!std::isfinite(d.origin))return {};
    if(d.playing&&grid&&grid->variable&&grid->beats.size()>1){
        const double projected=d.anchorPosition+(candidate-d.anchorSession)*.001*d.rate;
        if(!std::isfinite(projected))return {};
        const double direction=std::copysign(1.,d.rate);
        const auto boundaryAt=[&](double travel,bool pastBoundary=false){
            double beat=direction*grid->beatAt(direction*travel);
            if(!std::isfinite(beat))return std::numeric_limits<double>::quiet_NaN();
            if(pastBoundary)beat=std::nextafter(beat,std::numeric_limits<double>::infinity());
            return direction*grid->timeAt(direction*quantizedAt(beat,0.,1.,mode));
        };
        double travel=direction*projected;
        double distance=0;
        if(loop){
            const double length=loop->end-loop->start;
            if(!std::isfinite(length)||length<=0)return {};
            // In direction-of-travel coordinates the playhead always advances.
            // The forward loop excludes its end. Reverse excludes the same
            // track endpoint, which is the entry edge in these coordinates.
            const bool forward=direction>0;
            // The renderer can fold a reverse deck above the loop before it
            // enters the repeating span. That lead-in is not periodic.
            if(!forward&&projected>=loop->end)return candidate;
            const double entry=forward?loop->start:-loop->end;
            const double exit=forward?loop->end:-loop->start;
            const bool wrapped=forward?travel>=exit:travel>exit;
            if(wrapped)travel=entry+std::fmod(travel-exit,length);
            const auto inPass=[&](double boundary){return forward?boundary<exit:boundary<=exit;};
            const double boundary=boundaryAt(travel,wrapped&&!forward&&travel==entry);
            if(!std::isfinite(boundary))return {};
            if(inPass(boundary))distance=boundary-travel;
            else{
                const double next=boundaryAt(entry,!forward);
                if(!std::isfinite(next))return {};
                // Some short or unaligned loops never contain this division.
                if(!inPass(next))return candidate;
                distance=(exit-travel)+(next-entry);
            }
        }else distance=boundaryAt(travel)-travel;
        if(!std::isfinite(distance))return {};
        const double result=candidate+std::max(0.,distance)*1000./std::abs(d.rate);
        return std::isfinite(result)?std::optional<double>(result):std::nullopt;
    }
    const auto origin=d.anchorSession+(d.origin-d.anchorPosition)/d.rate*1000;
    const auto result=quantizedAt(candidate,origin,60000/(d.bpm*std::abs(d.rate)),mode);
    return std::isfinite(result)?std::optional<double>(result):std::nullopt;
}
std::optional<double> SyncPolicy::rateFor(const SyncDeck& leader,const SyncDeck& follower){
    if(!usable(leader)||!usable(follower))return {};
    double value=leader.bpm*std::abs(leader.rate)/follower.bpm;
    if(!std::isfinite(value)||value<=0)return {};
    while(value>std::sqrt(2.))value/=2;
    while(value<std::sqrt(.5))value*=2;
    return value;
}
int SyncPolicy::playingTarget(int deck,bool protectPlayingMaster)const{
    if(!index(deck))return -1;
    if(protectPlayingMaster&&deck==master&&decks[static_cast<size_t>(deck)].playing)return -1;
    if(index(master)&&master!=deck&&usable(decks[static_cast<size_t>(master)])&&decks[static_cast<size_t>(master)].playing)return master;
    for(int i=0;i<4;++i)if(i!=deck&&usable(decks[static_cast<size_t>(i)])&&decks[static_cast<size_t>(i)].playing)return i;
    return -1;
}
int SyncPolicy::target(int deck,bool allowStoppedMaster)const{
    const auto selected=playingTarget(deck,true);if(selected>=0||!allowStoppedMaster||!index(deck))return selected;
    for(const auto& d:decks)if(d.playing)return -1;
    return index(master)&&master!=deck&&usable(decks[static_cast<size_t>(master)])?master:-1;
}
std::vector<SyncPlacement> SyncPolicy::enableStopped(int deck)const{
    const auto leader=target(deck,true);if(leader<0||!index(deck)||!std::isfinite(now))return {};
    const auto& d=decks[static_cast<size_t>(deck)];const auto rate=rateFor(decks[static_cast<size_t>(leader)],d);if(!rate||d.playing||!std::isfinite(d.position))return {};
    return {{deck,now,d.position,(d.rate<0?-1:1)* *rate,false}};
}
std::vector<SyncPlacement> SyncPolicy::align(int deck,bool startPlaying)const{
    if(!index(deck)||!std::isfinite(now)||!std::isfinite(horizon)||horizon<0||!std::isfinite(launchAt))return {};
    const int leader=startPlaying?target(deck):playingTarget(deck,false);if(leader<0)return {};
    const auto& d=decks[static_cast<size_t>(deck)];const auto& m=decks[static_cast<size_t>(leader)];const auto matched=rateFor(m,d);
    if(!matched||!std::isfinite(d.position)||!std::isfinite(d.origin)||!std::isfinite(m.origin)||!std::isfinite(m.position))return {};
    const double rate=*matched,beat=60/d.bpm;
    if(startPlaying){
        if(d.rate<0||m.rate<0||!std::isfinite(m.anchorSession)||!std::isfinite(m.anchorPosition))return {};
        const auto beatMs=60000/(m.bpm*std::abs(m.rate));const auto origin=m.anchorSession+(m.origin-m.anchorPosition)/m.rate*1000;
        const auto fraction=phase((launchAt-origin)/beatMs);const auto nearest=std::floor((d.position-d.origin)/beat-fraction+.5);
        return {{deck,launchAt,d.origin+(nearest+fraction)*beat,rate,true,true,false,d.vinyl}};
    }
    if(d.rate<0||m.rate<0)return {{deck,now,d.position,(d.rate<0?-1:1)*rate,d.playing}};
    const double leaderBeat=60/m.bpm,leaderPhase=phase((m.position-m.origin)/leaderBeat);
    if(!d.playing)return {{deck,now,d.position+shortest(leaderPhase-phase((d.position-d.origin)/beat))*beat,rate,false}};
    if(!std::isfinite(d.horizonPosition))return {};
    const auto at=now+horizon;const auto wanted=phase(leaderPhase+horizon/1000*m.rate/leaderBeat);
    const auto error=shortest(wanted-phase((d.horizonPosition-d.origin)/beat))*beat;
    const auto duration=std::max(.25,std::abs(error)/(.16*std::abs(rate)));const auto temporary=rate+error/duration;
    return {{deck,at,d.horizonPosition,temporary,true,false,true,false,1},{deck,at+duration*1000,d.horizonPosition+temporary*duration,rate,true,false,true,false,2}};
}
std::vector<SyncRateChange> SyncPolicy::followers(int changedDeck)const{
    std::vector<SyncRateChange> changes;if(!index(changedDeck))return changes;
    for(int i=0;i<4;++i)if(i!=changedDeck&&decks[static_cast<size_t>(i)].sync&&target(i,true)==changedDeck){const auto rate=rateFor(decks[static_cast<size_t>(changedDeck)],decks[static_cast<size_t>(i)]);if(rate){const auto& d=decks[static_cast<size_t>(i)];const auto wanted=(d.rate<0?-1:1)* *rate,current=d.held&&d.heldTransport?d.heldRate:d.rate;if(std::abs(wanted-current)>=1e-9)changes.push_back({i,wanted,d.held&&d.heldLocal,!d.held});}}
    return changes;
}
SyncCarryResult SyncPolicy::carry(int deck,double wanted,const SyncPendingAction& pending,const SyncFollowChange& change,const std::string& self)const{
    SyncCarryResult result;
    if(!index(deck)||!std::isfinite(wanted)||wanted==0||std::abs(wanted)>8||!std::isfinite(now)||!std::isfinite(pending.placement.at)||!std::isfinite(change.at)||!std::isfinite(change.from)||!std::isfinite(change.to))return result;
    const auto& d=decks[static_cast<size_t>(deck)];
    if(!d.loaded||!d.sync||!d.held||pending.peer!=self||self.empty()||pending.sequence<=0||pending.loadKey.empty()||pending.loadKey!=d.loadKey||pending.placement.deck!=deck||pending.placement.at<=now)return result;
    if(pending.transport&&(!std::isfinite(pending.placement.position)||pending.placement.position<0||pending.placement.position>86400||!std::isfinite(pending.placement.rate)||pending.placement.rate==0||std::abs(pending.placement.rate)>8||pending.placement.slide<0||pending.placement.slide>2))return result;
    if(pending.transport&&pending.placement.slide&&d.playing){auto plan=align(deck);if(!plan.empty()){result.kind=SyncCarryResult::Kind::realign;result.plan=std::move(plan);return result;}}
    if(pending.transport){auto placement=pending.placement;placement.at=retime(placement.at,change.at,change.from,change.to,now);placement.rate=wanted;placement.slide=0;result.kind=SyncCarryResult::Kind::transport;result.plan.push_back(placement);return result;}
    result.kind=SyncCarryResult::Kind::deferred;result.dueAt=pending.placement.at+30;result.guard={pending.peer,pending.loadKey,pending.sequence};return result;
}
std::vector<SyncPlacement> SyncPolicy::finishCarry(int deck,const SyncCarryResult& pending,const std::string& currentPeer,std::int64_t currentSequence)const{
    if(!index(deck)||pending.kind!=SyncCarryResult::Kind::deferred||!std::isfinite(now)||!std::isfinite(pending.dueAt)||now<pending.dueAt)return {};
    const auto& d=decks[static_cast<size_t>(deck)];if(!d.loaded||!d.sync||!d.playing||pending.guard.peer.empty()||pending.guard.sequence<=0||pending.guard.peer!=currentPeer||pending.guard.sequence!=currentSequence||pending.guard.loadKey.empty()||pending.guard.loadKey!=d.loadKey)return {};
    return align(deck);
}
std::optional<int> SyncPolicy::automaticMaster(int deck,bool willPlay)const{
    if(!index(deck))return {};
    if(!willPlay&&deck==master){for(int i=0;i<4;++i)if(i!=deck&&decks[static_cast<size_t>(i)].playing&&usable(decks[static_cast<size_t>(i)]))return i;}
    else if(willPlay&&deck!=master){if(!index(master)||!decks[static_cast<size_t>(master)].playing||!usable(decks[static_cast<size_t>(master)]))return deck;}
    return {};
}
}
