#include "SharedSession.h"
#include "NativeSyncStart.h"
namespace syzygy {
namespace {
juce::String loadKey(const juce::var& load){return load["peer"].toString()+":"+juce::String(static_cast<juce::int64>(load["seq"]));}
}
juce::var SharedSession::syncPending(int deck)const{
    const auto transport=timelines.transport(deck),loop=timelines.loop(deck);
    return loop.isObject()&&(!transport.isObject()||newer(eventStamp(transport),eventStamp(loop)))?loop:transport;
}
std::optional<SyncPolicy> SharedSession::syncState(){
    if(!enabled||!clock.synced()||!syncMetadata)return {};
    SyncPolicy p;p.now=now();p.horizon=clock.horizon();p.launchAt=p.now;
    const auto selected=journal.winner("session.masterDeck");p.master=selected.isObject()?static_cast<int>(selected["value"]):0;
    for(int i=0;i<4;++i){auto& d=p.decks[static_cast<size_t>(i)];const auto load=timelines.load(i),current=timelines.transportAt(i,p.now),pending=syncPending(i);const auto grid=syncMetadata(i);
        d.loaded=load.isObject()&&!load["identity"].toString().isEmpty()&&grid.has_value();if(!d.loaded)continue;
        d.bpm=grid->first;d.origin=grid->second;d.loadKey=loadKey(load).toStdString();d.sync=static_cast<double>(journal.winner("deck"+juce::String(i)+".syncOn")["value"])==1;
        d.rate=current.isObject()?static_cast<double>(current["rate"]):1.;d.playing=current.isObject()&&static_cast<bool>(current["playing"]);d.anchorSession=current.isObject()?static_cast<double>(current["at"]):p.now;d.anchorPosition=current.isObject()?static_cast<double>(current["pos"]):0.;
        d.position=d.anchorPosition+(d.playing?std::max(0.,p.now-d.anchorSession)*.001*d.rate:0.);d.horizonPosition=d.anchorPosition+(d.playing?std::max(0.,p.now+p.horizon-d.anchorSession)*.001*d.rate:0.);
        if(syncPositionOverride)if(const auto position=syncPositionOverride(i);position&&std::isfinite(*position))d.position=*position;
        d.held=pending.isObject()&&static_cast<double>(pending["at"])>p.now;d.heldLocal=d.held&&pending["peer"].toString()==self;d.heldTransport=d.held&&pending["t"].toString()=="deck-transport";d.heldRate=d.heldTransport?static_cast<double>(pending["rate"]):d.rate;
    }return p;
}
void SharedSession::applyFollowFact(const juce::var& fact){
    if(!validFollowFact(fact))return;
    if(clock.settled()&&static_cast<double>(fact["at"])>now()+10000){++farFutureDrops;return;}
    const auto result=follows.ingest(fact);if(result==FollowJournal::Result::full)error("Shared follow metadata limit reached");
    if(result!=FollowJournal::Result::invalid&&result!=FollowJournal::Result::full)observeAuthorSequence(fact);
}
bool SharedSession::requestFollow(int deck,int source,double rate,const SyncFollowChange& change){
    if(!enabled||!clock.synced())return false;
    const auto load=timelines.load(deck),sourceLoad=timelines.load(source);
    const auto fact=object({{"t","deck-follow"},{"deck",deck},{"peer",self},{"seq",sequence+1},{"at",now()},{"loadPeer",load["peer"]},{"loadSeq",load["seq"]},{"sourceDeck",source},{"sourceLoadPeer",sourceLoad["peer"]},{"sourceLoadSeq",sourceLoad["seq"]},{"rate",rate},{"change",object({{"at",change.at},{"from",change.from},{"to",change.to}})}});
    if(!validFollowFact(fact)||!followFitsLoad(load,fact)||!sourceLoad.isObject()||sourceLoad["identity"].toString().isEmpty())return false;
    if(follows.ingest(fact)!=FollowJournal::Result::retained)return false;observeAuthorSequence(fact);
    for(const auto& peer:compatible)sendTo(peer,fact);processFollow();notify();return true;
}
bool SharedSession::followTempo(int source,const SyncFollowChange& change){
    const auto p=syncState();if(!p||source<0||source>=4)return false;
    bool ok=true;for(const auto& follower:p->followers(source))ok=requestFollow(follower.deck,source,follower.rate,change)&&ok;return ok;
}
bool SharedSession::setSync(int deck,bool on){
    if(deck<0||deck>=4||!enabled||!clock.synced())return false;const auto p=syncState();if(on&&(!p||!p->decks[static_cast<size_t>(deck)].loaded||p->decks[static_cast<size_t>(deck)].bpm<=0))return false;
    const auto path="deck"+juce::String(deck)+".syncOn";const auto authored=sequence+1;control(path,on?1.:0.);const auto selected=journal.winner(path);if(selected["peer"].toString()!=self||static_cast<juce::int64>(selected["seq"])!=authored)return false;
    if(!on)return true;const auto state=syncState();const auto plan=state->decks[static_cast<size_t>(deck)].playing?state->align(deck):state->enableStopped(deck);return plan.empty()||syncPlan(deck,plan);
}
bool SharedSession::setSyncMaster(int deck){
    if(deck<0||deck>=4||!enabled||!clock.synced())return false;const auto authored=sequence+1;control("session.masterDeck",deck);const auto selected=journal.winner("session.masterDeck");if(selected["peer"].toString()!=self||static_cast<juce::int64>(selected["seq"])!=authored)return false;
    const auto p=syncState();if(!p)return true;const auto rate=p->decks[static_cast<size_t>(deck)].rate;return followTempo(deck,{p->now,rate,rate});
}
bool SharedSession::startSync(int deck){const auto p=syncState();if(!p||deck<0||deck>=4||!p->decks[static_cast<size_t>(deck)].sync)return false;const auto plan=nativeSyncStart(p->align(deck,true));return !plan.empty()&&syncPlan(deck,plan);}
void SharedSession::projectMasterFrom(const juce::var& intent){
    if(intent["peer"].toString()!=self)return;const auto selected=timelines.transport(intent["deck"]);if(!selected.isObject()||selected["peer"]!=intent["peer"]||selected["seq"]!=intent["seq"])return;
    if(const auto p=syncState())if(const auto master=p->automaticMaster(intent["deck"],selected["playing"]))control("session.masterDeck",*master);
}
void SharedSession::processFollow(){
    if(processingFollow)return;
    if(!enabled||!connected||follows.empty()){followTimer.stopTimer();return;}
    juce::ScopedValueSetter<bool> guard(processingFollow,true);const auto state=syncState();if(!state){followTimer.stopTimer();return;}
    double deadline=std::numeric_limits<double>::infinity();
    for(int i=0;i<4;++i){const auto load=timelines.load(i);const auto p=syncState();if(!p)break;const auto& d=p->decks[static_cast<size_t>(i)];
        const auto request=follows.winner(load,[&](const juce::var& f){
            if(!d.loaded||!d.sync)return false;const auto stamp=eventStamp(f);const auto sync=journal.winner("deck"+juce::String(i)+".syncOn"),master=journal.winner("session.masterDeck");if(sync.isObject()&&newer(stamp,eventStamp(sync))||master.isObject()&&newer(stamp,eventStamp(master)))return false;
            const int leader=f["sourceDeck"];if(p->target(i,true)!=leader)return false;const auto source=timelines.load(leader);if(source["peer"]!=f["sourceLoadPeer"]||source["seq"]!=f["sourceLoadSeq"])return false;
            const auto matched=SyncPolicy::rateFor(p->decks[static_cast<size_t>(leader)],d);return matched&&std::abs((d.rate<0?-1:1)* *matched-static_cast<double>(f["rate"]))<1e-8;
        });if(!request.isObject())continue;
        const auto action=syncPending(i);const bool future=action.isObject()&&static_cast<double>(action["at"])>p->now;
        const bool loopCarry=action.isObject()&&action["t"].toString()=="deck-loop"&&static_cast<double>(request["at"])<static_cast<double>(action["at"]);
        const auto owner=(future||loopCarry)?action["peer"].toString():request["peer"].toString();const bool orphan=owner!=self&&!peers.contains(owner);if(owner!=self&&!(orphan&&authority==self))continue;
        if(future&&orphan){deadline=std::min(deadline,static_cast<double>(action["at"])+30);continue;}
        const double rate=request["rate"];
        if(loopCarry||future){
            SyncPendingAction pending;pending.transport=!loopCarry;pending.peer=owner.toStdString();pending.loadKey=loadKey(load).toStdString();pending.sequence=static_cast<juce::int64>(action["seq"]);pending.placement={i,action["at"],future&&!loopCarry?static_cast<double>(action["pos"]):d.position,future&&!loopCarry?static_cast<double>(action["rate"]):d.rate,loopCarry?d.playing:static_cast<bool>(action["playing"]),static_cast<bool>(action["launch"]),static_cast<bool>(action["seamless"]),static_cast<bool>(action["ramp"]),static_cast<int>(action["slide"])};
            if(!loopCarry&&std::abs(pending.placement.rate-rate)<1e-9)continue;
            auto initial=*p;if(loopCarry){initial.now=std::min(static_cast<double>(request["at"]),pending.placement.at-.001);initial.decks[static_cast<size_t>(i)].held=true;}
            const auto c=request["change"];const auto carried=initial.carry(i,rate,pending,{c["at"],c["from"],c["to"]},owner.toStdString());
            if(carried.kind==SyncCarryResult::Kind::deferred){if(p->now<carried.dueAt){deadline=std::min(deadline,carried.dueAt);continue;}const auto plan=p->finishCarry(i,carried,owner.toStdString(),pending.sequence);if(!plan.empty()&&syncPlan(i,plan))++followAppliedCount;}
            else if(!carried.plan.empty()&&syncPlan(i,carried.plan))++followAppliedCount;
        }else if(std::abs(d.rate-rate)>1e-9&&transport(i,d.position,rate,d.playing,false,false,false,p->now))++followAppliedCount;
    }
    if(std::isfinite(deadline)){++followDeferredCount;followTimer.startTimer(juce::jlimit(1,250,static_cast<int>(std::ceil(std::max(1.,deadline-now())))));}else followTimer.stopTimer();
}
}
