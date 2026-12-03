#include "SharedSession.h"
#include "SharedHandoff.h"
namespace syzygy {
// Call only after schema, time-window and journal acceptance checks. Restored
// own-author facts must reserve their numbers before any application callback.
void SharedSession::observeAuthorSequence(const juce::var& fact){
    if(fact["peer"].toString()==self)sequence=std::max(sequence,static_cast<juce::int64>(fact["seq"]));
    const auto type=fact["t"].toString();if(type=="deck-retire"&&fact["cancelPeer"].toString()==self)sequence=std::max(sequence,static_cast<juce::int64>(fact["through"]));
    if(type=="deck-transport"||type=="deck-loop")if(auto* targets=fact["retireTargets"].getArray())for(const auto& target:*targets)if(target["peer"].toString()==self)sequence=std::max(sequence,static_cast<juce::int64>(target["through"]));
}
void SharedSession::notify(){if(changed)changed();}
void SharedSession::error(const juce::String& text){if(failed)failed(text);}
void SharedSession::sendTo(const juce::String& peer,const juce::var& data){if(connected&&peers.contains(peer)&&!bridge.send(object({{"t","relay"},{"to",peer},{"data",data}})))error("Room control queue is full");}
void SharedSession::hello(const juce::String& peer,bool acknowledgement){
    auto data=object({{"t","native-hello"},{"version",1},{"capability","mixer-clock-decks-cues-loops-jog-mt-fx-color-grid-syncui-18"},{"sharedJogMode",true},{"ack",acknowledgement}});
#if defined(SYZYGY_SOURCE_ONLY)
    data.getDynamicObject()->setProperty("sharedCrossfader",true);
    data.getDynamicObject()->setProperty("sharedHandoff",true);
#endif
    sendTo(peer,data);
}
void SharedSession::repair(const juce::String& peer,bool snapshot){sendTo(peer,object({{"t",snapshot?"native-snapshot":"native-facts"},{"version",1},{"facts",journal.snapshot(jogModePeers.contains(peer)?ControlJournal::SnapshotScope::all:ControlJournal::SnapshotScope::legacy,crossfaderPeers.contains(peer))},{"deckFacts",timelines.snapshot()},{"cueFacts",cues.snapshot()},{"jogFacts",jogs.snapshot()},{"gridFacts",grids.snapshot()},{"followFacts",follows.snapshot()}}));}
void SharedSession::applyDeckFact(const juce::var& fact,bool local){
    if(!validDeckFact(fact))return;
    const auto type=fact["t"].toString();
    if(clock.settled()&&!withinScheduleWindow(fact["at"],now(),type=="deck-transport"||type=="deck-loop")){++farFutureDrops;return;}
    if(clock.synced())timelines.advance(now());
    const auto result=timelines.ingest(fact);
    if(result!=DeckTimeline::Result::invalid)observeAuthorSequence(fact);
    if(result!=DeckTimeline::Result::invalid&&result!=DeckTimeline::Result::duplicate){cues.observeLoad(fact);jogs.observeLoad(fact);grids.observeLoad(fact);follows.observeLoad(fact);}
    if(deckApplied&&(result==DeckTimeline::Result::changed||local&&result==DeckTimeline::Result::retained)){
        const int deck=fact["deck"];deckApplied(deck,timelines.load(deck),timelines.transport(deck),local);
    }
    if(local&&(result==DeckTimeline::Result::changed||result==DeckTimeline::Result::retained)&&(fact["t"].toString()=="deck-transport"||fact["t"].toString()=="deck-loop"&&fact["placement"].isObject())){
        projectMasterFrom(fact);
    }
}
bool SharedSession::applyTransportPlan(const juce::var& facts){
    if(!validTransportPlan(facts))return false;
    if(clock.settled())for(const auto& fact:*facts.getArray())if(!withinScheduleWindow(fact["at"],now(),true)){++farFutureDrops;return false;}
    const auto result=timelines.ingestTransportPlan(facts);if(result==DeckTimeline::Result::invalid)return false;
    for(const auto& fact:*facts.getArray())observeAuthorSequence(fact);
    if(clock.synced())timelines.advance(now());
    if(result!=DeckTimeline::Result::duplicate&&deckApplied){const int deck=facts.getArray()->getReference(0)["deck"];deckApplied(deck,timelines.load(deck),timelines.transport(deck),facts.getArray()->getReference(0)["peer"].toString()==self);}
    if(result!=DeckTimeline::Result::duplicate)projectMasterFrom(facts.getArray()->getReference(facts.getArray()->size()-1));
    return true;
}
void SharedSession::applyGridFact(const juce::var& fact){if(!validGridFact(fact))return;if(clock.settled()&&!withinScheduleWindow(fact["at"],now(),false)){++farFutureDrops;return;}const auto result=grids.ingest(fact);if(result!=GridJournal::Result::invalid&&result!=GridJournal::Result::full)observeAuthorSequence(fact);if(result==GridJournal::Result::full)error("Shared grid metadata limit reached");if(result==GridJournal::Result::retained&&gridApplied)gridApplied(fact["deck"]);}
void SharedSession::applyJogFact(const juce::var& fact){
    if(!validJogFact(fact)||clock.settled()&&!withinScheduleWindow(fact["at"],now(),false))return;
    const auto result=jogs.ingest(fact);if(result!=JogJournal::Result::invalid)observeAuthorSequence(fact);if(result==JogJournal::Result::retained&&jogApplied)jogApplied(fact["deck"]);
}
void SharedSession::applyCueFact(const juce::var& fact){
    if(!validCueFact(fact))return;
    if(clock.settled()&&!withinScheduleWindow(fact["at"],now(),false)){++farFutureDrops;return;}
    const auto result=cues.ingest(fact);if(result!=CueJournal::Result::invalid&&result!=CueJournal::Result::full)observeAuthorSequence(fact);if(result==CueJournal::Result::full)error("Shared cue metadata limit reached");
    if(result==CueJournal::Result::retained&&cuesApplied)cuesApplied(fact["deck"]);
}
void SharedSession::applyFact(const juce::var& fact,bool local,bool repairSameStamp){
        if(!validControl(fact))return;if(clock.settled()&&!withinScheduleWindow(fact["at"],now(),false)){++farFutureDrops;return;}
        const auto result=journal.ingest(fact,repairSameStamp);if(result!=ControlJournal::Result::invalid)observeAuthorSequence(fact);if(result==ControlJournal::Result::changed){if(controlApplied)controlApplied(journal.winner(fact["path"].toString()),local);}
        else if(local&&result!=ControlJournal::Result::invalid&&controlApplied)controlApplied(journal.winner(fact["path"].toString()),false);
        if(!local)++receivedControls;
    }
void SharedSession::wire(const juce::String& from,const juce::var& data){
        const auto type=data["t"].toString();const auto local=localNow();
        if(type=="ping"){const double t0=data["t0"];if(eventNumber(data["t0"])&&std::isfinite(t0))sendTo(from,object({{"t","pong"},{"t0",t0},{"t1",clock.now(local)},{"t2",now()}}));return;}
        if(type=="pong"){if(eventNumber(data["t0"])&&eventNumber(data["t1"])&&eventNumber(data["t2"])){
            const double rtt=local-static_cast<double>(data["t0"]);if(std::isfinite(rtt)&&rtt>=0&&rtt<=15000){
                roundTrips.add(rtt);if(handoffPeers.contains(from))handoffPongs[from]={local,rtt};
            }
            clock.addSample(data["t0"],data["t1"],data["t2"],local,from==authority);}return;}
        if(type=="native-hello"){
            if(static_cast<int>(data["version"])!=1||data["capability"].toString()!="mixer-clock-decks-cues-loops-jog-mt-fx-color-grid-syncui-18"){error("Incompatible native session capabilities");return;}
            if(data["sharedJogMode"].isBool()&&static_cast<bool>(data["sharedJogMode"]))jogModePeers.insert(from);else jogModePeers.erase(from);
#if defined(SYZYGY_SOURCE_ONLY)
            if(data["sharedCrossfader"].isBool()&&static_cast<bool>(data["sharedCrossfader"]))crossfaderPeers.insert(from);else crossfaderPeers.erase(from);
            if(data["sharedHandoff"].isBool()&&static_cast<bool>(data["sharedHandoff"]))handoffPeers.insert(from);else handoffPeers.erase(from);
#endif
            const bool fresh=compatible.insert(from).second;if(!static_cast<bool>(data["ack"]))hello(from,true);if(fresh){if(authority==self)repair(from,true);else if(from==authority)sendTo(from,object({{"t","native-resync"}}));}notify();return;
        }
        if(!compatible.contains(from))return;
        if(type=="handoff-state"){
            if(!handoffPeers.contains(from)||!handoffInteger(data["deck"],0,3))return;
            const int deck=data["deck"];
            acceptHandoffPacket(handoffStates[static_cast<size_t>(deck)],data,timelines.load(deck),from,now(),clock.horizon());
            return;
        }
        if(type=="native-jog-mode-facts"){
            // A legacy host cannot retain the four VINYL switches for updated guests.
            if(authority==self||from==authority||jogModePeers.contains(authority)||!jogModePeers.contains(from))return;
            const auto* rows=data["facts"].getArray();
            if(!rows||rows->size()>4*sharedControlAuthorLimit)return;
            for(const auto& fact:*rows)if(jogModePath(fact["path"].toString()))applyFact(fact,false);
            notify();return;
        }
        if(type=="cursor"){cursors.receive(from,data,local);return;}
        if(type=="deck-plan"){const auto facts=data["facts"];if(!validTransportPlan(facts))return;for(const auto& fact:*facts.getArray())if(fact["peer"].toString()!=from)return;applyTransportPlan(facts);notify();return;}
        if(type=="deck-follow"){if(data["peer"].toString()==from)applyFollowFact(data);processFollow();notify();return;}
        if(type=="grid-edit"){if(data["peer"].toString()==from)applyGridFact(data);return;}
        if(type=="deck-jog"){if(data["peer"].toString()==from)applyJogFact(data);return;}
        if(type=="cue-edit"){applyCueFact(data);notify();return;}
        if(type=="control"){
            const auto path=data["path"].toString();const auto before=journal.winner(path);
            if(crossfaderControlPath(path)&&!crossfaderPeers.contains(from))return;
            applyFact(data,false);
            const auto after=journal.winner(path);
            const auto same=[](const juce::var& a,const juce::var& b){return a.isObject()&&b.isObject()&&a["peer"]==b["peer"]&&a["seq"]==b["seq"]&&a["at"]==b["at"];};
            if(clock.synced()&&validControl(data)&&same(after,data)&&!same(before,after))freshControlLateness.add(std::max(0.,clock.now(local)-static_cast<double>(data["at"])));
            notify();return;}
        if(type=="deck-load"||type=="deck-transport"||type=="deck-loop"||type=="deck-retire"){applyDeckFact(data,false);notify();return;}
        if(type=="native-resync"){if(authority==self)repair(from,true);return;}
        if(type=="native-snapshot"||type=="native-facts"){
            if(type=="native-snapshot"&&from!=authority)return;if(type=="native-facts"&&authority!=self)return;
            const auto* rows=data["facts"].getArray();const auto* deckRows=data["deckFacts"].getArray();const auto* cueRows=data["cueFacts"].getArray();const auto* jogRows=data["jogFacts"].getArray();const auto* gridRows=data["gridFacts"].getArray();const auto* followRows=data["followFacts"].getArray();if(!rows||rows->size()>sharedControlFactLimit||!deckRows||deckRows->size()>2048||!cueRows||cueRows->size()>1024||!jogRows||jogRows->size()>1024||!gridRows||gridRows->size()>1024||!followRows||followRows->size()>1024)return;
            for(const auto& fact:*rows)if(!crossfaderControlPath(fact["path"].toString())||crossfaderPeers.contains(from))applyFact(fact,false,true);
            for(const auto& fact:*deckRows)applyDeckFact(fact,false);for(const auto& fact:*cueRows)applyCueFact(fact);for(const auto& fact:*jogRows)applyJogFact(fact);for(const auto& fact:*gridRows)applyGridFact(fact);for(const auto& fact:*followRows)applyFollowFact(fact);processFollow();notify();
        }
    }
void SharedSession::message(const juce::var& event){
        if(!enabled)return;const auto kind=event["t"].toString();if(kind=="ready"){helperProcessId=event["processId"];return;}if(kind=="error"){error(event["message"].toString());return;}
        if(kind=="transport-evidence"){transportEvidence=event;return;}
        if(kind=="binary"){++binaryFallbackMessages;return;}
        if(kind.startsWith("track-")){if(kind!="track-offer"||(connected&&compatible.contains(event["from"].toString())))if(trackEvent)trackEvent(event);return;}
        if(kind=="relay"){const auto from=event["from"].toString();if(connected&&peers.contains(from))wire(from,event["data"]);return;}
        if(kind!="state")return;if(event["room"].toString().isNotEmpty())room=event["room"].toString();phase=event["phase"].toString();const auto path=event["path"].toString();transportPath=(path=="direct"||path=="mixed")?path:"relay";const bool wasConnected=connected;connected=phase=="joined";
        if(connected){memberNames=event["names"].clone();const auto host=event["host"].toString();if(host!=authority){authority=host;clock.referenceChanged(authority==self);fastPings=0;nextPing=0;lastClockStepPerf=localNow();}
            std::set<juce::String> members;if(auto* ids=event["peers"].getArray())for(const auto& id:*ids)members.insert(id.toString());
            for(auto it=compatible.begin();it!=compatible.end();)if(!members.contains(*it)){jogModePeers.erase(*it);crossfaderPeers.erase(*it);handoffPeers.erase(*it);handoffPongs.erase(*it);it=compatible.erase(it);}else ++it;
            peers=std::move(members);juce::StringArray cursorMembers;for(const auto& peer:peers)cursorMembers.add(peer);cursors.members(cursorMembers,event["names"],event["boots"]);clock.peerCount=static_cast<int>(peers.size());if(!seeded){seeded=true;if(authority==self&&seed)seed();}
            if(!wasConnected){joinedAt=localNow();nextRepair=0;fastPings=0;nextPing=0;}
            for(const auto& peer:peers){const auto boot=event["boots"][juce::Identifier(peer)].toString();if(!wasConnected||!boots.contains(peer)||boots[peer]!=boot){
                compatible.erase(peer);jogModePeers.erase(peer);crossfaderPeers.erase(peer);handoffPeers.erase(peer);handoffPongs.erase(peer);
                for(auto& saved:handoffStates)if(saved["peer"].toString()==peer)saved=juce::var{};
                boots[peer]=boot;joinedAt=localNow();hello(peer);
            }}
        }processFollow();notify();
    }
void SharedSession::timerCallback(){
        const auto local=localNow();if(local-lastSlew>=100){clock.slew(100);lastSlew=local;}
        if(clock.synced())timelines.advance(clock.now(local));
        processFollow();if(!connected)return;if(local>=nextPing){for(const auto& peer:peers)sendTo(peer,object({{"t","ping"},{"t0",local}}));++fastPings;nextPing=local+(fastPings<30?100:1000);}
        if(local>=nextRepair){for(const auto& peer:compatible){if(authority==self)repair(peer,true);else if(peer==authority)repair(peer,false);
            else if(compatible.contains(authority)&&!jogModePeers.contains(authority)&&jogModePeers.contains(peer))
                sendTo(peer,object({{"t","native-jog-mode-facts"},{"facts",journal.snapshot(ControlJournal::SnapshotScope::jogModes)}}));}nextRepair=local+2500;}
        if(local-joinedAt>5000&&compatible.size()<peers.size()){error("Peer did not complete the native session handshake; use matching native builds");joinedAt=local+60000;}
    }
double SharedSession::localNow(){return juce::Time::getMillisecondCounterHiRes();}
bool SharedSession::handoffNetworkFresh()const{
    const auto local=localNow();
    return handoffReady()&&std::all_of(handoffPeers.begin(),handoffPeers.end(),[&](const auto& peer){
        const auto found=handoffPongs.find(peer);
        return found!=handoffPongs.end()&&local-found->second.first<2500&&found->second.second<180;
    });
}
bool SharedSession::ownsHandoffDeck(int deck)const{
    if(!connected||deck<0||deck>=4)return false;
    const auto load=timelines.load(deck);
    return load["peer"].toString()==self&&handoffId(load["identity"],64);
}
bool SharedSession::publishHandoff(int deck,const juce::var& track,const juce::var& entry,bool ready,bool armed,double bpm,juce::int64 downbeat){
    if(!ownsHandoffDeck(deck)||!clock.synced()||handoffPeers.empty())return false;
    const auto load=timelines.load(deck);
    const auto at=now();
    const auto message=object({{"t","handoff-state"},{"version",1},{"peer",self},{"seq",sequence+1},
        {"deck",deck},{"loadSeq",load["seq"]},{"at",at},{"expires",at+handoffLifetimeMs},
        {"track",track},{"entry",entry},{"ready",ready},{"armed",armed},{"bpm",bpm},{"downbeat",downbeat}});
    if(track["identity"]!=load["identity"]||!validHandoffPacket(message))return false;
    ++sequence;
    for(const auto& peer:handoffPeers)sendTo(peer,message);
    return true;
}
juce::var SharedSession::handoffState(int deck)const {
    if(!connected||deck<0||deck>=4)return {};
    const auto& cached=handoffStates[static_cast<size_t>(deck)];
    const auto load=timelines.load(deck);
    if(!cached.isObject()||!handoffPeers.contains(cached["peer"].toString())||load["peer"]!=cached["peer"]
        ||load["seq"]!=cached["loadSeq"]||load["identity"]!=cached["track"]["identity"]
        ||static_cast<double>(cached["expires"])<=now())return {};
    return cached;
}
double SharedSession::now()const{return clock.now(localNow());}
bool SharedSession::active()const{return enabled;}
juce::String SharedSession::peerId()const{return self;}
bool SharedSession::publishCursor(double x,double y,const juce::String& target,double u,double v,bool pressed){
    if(!enabled||!connected||compatible.empty())return false;
    const auto packet=object({{"t","cursor"},{"seq",cursorSequence+1},{"x",x},{"y",y},{"target",target},{"u",u},{"v",v},{"pressed",pressed}});
    if(!CursorPresence::valid(packet))return false;++cursorSequence;for(const auto& peer:compatible)sendTo(peer,packet);return true;
}
SharedSession::~SharedSession(){stop();}
void SharedSession::start(const juce::File& node,const juce::File& script,const juce::var& config){stop();clock=SessionClock{};clock.onStep=[this](double){lastClockStepPerf=localNow();if(clockStepped)clockStepped();};self=config["peer"].toString();if(self.isEmpty())self=juce::Uuid().toString().removeCharacters("-").substring(0,8);if(!validPeer(self))throw std::runtime_error("Invalid native peer identity");enabled=true;lastSlew=localNow();bridge.onMessage=[this](const auto& value){message(value);};bridge.start(node,script);auto command=config.clone();command.getDynamicObject()->setProperty("t","start");command.getDynamicObject()->setProperty("peer",self);if(!bridge.send(command))throw std::runtime_error("Cannot queue native room request");startTimer(100);}
void SharedSession::stop(){followTimer.stopTimer();stopTimer();enabled=false;connected=false;memberNames=juce::var{};cursors.clear();cursorSequence=0;bridge.stop();journal.clear();timelines.clear();cues.clear();jogs.clear();grids.clear();follows.clear();followAppliedCount=followDeferredCount=0;peers.clear();compatible.clear();jogModePeers.clear();crossfaderPeers.clear();handoffPeers.clear();handoffStates={};handoffPongs.clear();boots.clear();authority.clear();seeded=false;sequence=0;phase="offline";receivedControls=lateControls=farFutureDrops=binaryFallbackMessages=0;lateControlMaxMs=0;roundTrips.clear();freshControlLateness.clear();}
void SharedSession::disconnect(){followTimer.stopTimer();connected=false;enabled=false;cursors.clear();stopTimer();phase="offline";peers.clear();compatible.clear();jogModePeers.clear();crossfaderPeers.clear();handoffPeers.clear();handoffStates={};handoffPongs.clear();clock.peerCount=0;bridge.send(object({{"t","quit"}}));notify();}
void SharedSession::reconnect(){bridge.send(object({{"t","reconnect"}}));}
void SharedSession::requestTransportEvidence(){transportEvidence=juce::var{};bridge.send(object({{"t","transport-evidence"}}));}
void SharedSession::handoff(const juce::String& peer){bridge.send(object({{"t","handoff"},{"peer",peer}}));}
void SharedSession::control(const juce::String& path,double value,std::optional<double> at){
        if(!enabled||!validSharedControlValue(path,value))return;
        const auto fact=object({{"t","control"},{"scope","shared"},{"path",path},{"value",value},{"ramp",instantControlPath(path)?0:12},{"at",at.value_or(now()+(masterTempoPath(path)?clock.horizon():0.))},{"seq",++sequence},{"peer",self}});
        applyFact(fact,true);
        for(const auto& peer:(crossfaderControlPath(path)?crossfaderPeers:jogModePath(path)?jogModePeers:compatible))sendTo(peer,fact);
        notify();
    }
bool SharedSession::loadTrack(int deck,const juce::String& identity,double duration,const juce::String& analysisHash,std::optional<double> at,std::optional<double> initialCuePoint,juce::var initialLoop){
    if(!enabled)return false;
    const auto fact=object({{"t","deck-load"},{"deck",deck},{"identity",identity},{"analysisHash",analysisHash},{"duration",duration},{"peer",self},{"seq",sequence+1},{"at",at.value_or(now())}});
    if(!validDeckFact(fact))return false;
    juce::var point;
    if(initialCuePoint){point=object({{"t","cue-edit"},{"deck",deck},{"slot",-1},{"loadPeer",self},{"loadSeq",sequence+1},{"cue",object({{"timeSec",*initialCuePoint}})},{"peer",self},{"seq",sequence+2},{"at",fact["at"]}});if(!validCueFact(point)||!cueFitsLoad(fact,point))return false;}
    juce::var loopSeed;
    if(initialLoop.isObject()){
        loopSeed=initialLoop.clone();auto* o=loopSeed.getDynamicObject();o->setProperty("t","deck-loop");o->setProperty("deck",deck);o->setProperty("peer",self);o->setProperty("seq",sequence+(point.isObject()?3:2));o->setProperty("at",fact["at"]);o->setProperty("loadPeer",self);o->setProperty("loadSeq",sequence+1);o->setProperty("placement",juce::var{});
        if(!validDeckFact(loopSeed)||!sameLoad(fact,loopSeed))return false;
    }
    sequence+=1+(point.isObject()?1:0)+(loopSeed.isObject()?1:0);applyDeckFact(fact,true);
    // Seed every load candidate, including a temporarily losing one. A later
    // snapshot/order change must not replace its author's prepared cue point.
    if(point.isObject())applyCueFact(point);
    if(loopSeed.isObject())applyDeckFact(loopSeed,true);
    for(const auto& peer:compatible){sendTo(peer,fact);if(point.isObject())sendTo(peer,point);if(loopSeed.isObject())sendTo(peer,loopSeed);}notify();return true;
}
bool SharedSession::transport(int deck,double pos,double rate,bool playing,bool launch,bool seamless,bool ramp,std::optional<double> at){
    if(!enabled)return false;const auto loaded=timelines.load(deck);if(!loaded.isObject()||loaded["identity"].toString().isEmpty())return false;
    const auto fact=object({{"t","deck-transport"},{"deck",deck},{"loadPeer",loaded["peer"]},{"loadSeq",loaded["seq"]},{"pos",pos},{"rate",rate},{"playing",playing},{"launch",launch},{"seamless",seamless},{"ramp",ramp},{"peer",self},{"seq",sequence+1},{"at",at.value_or(now())}});
    if(!validDeckFact(fact)||!sameLoad(loaded,fact)||!withinScheduleWindow(fact["at"],now(),true))return false;++sequence;applyDeckFact(fact,true);for(const auto& peer:compatible)sendTo(peer,fact);notify();return true;
}
bool SharedSession::syncPlan(int deck,const std::vector<SyncPlacement>& plan){
    if(!enabled||!clock.synced()||plan.empty()||plan.size()>2)return false;
    const auto load=timelines.load(deck);if(!load.isObject()||load["identity"].toString().isEmpty())return false;
    juce::Array<juce::var> facts;juce::int64 next=sequence;
    for(const auto& p:plan){if(p.deck!=deck||!withinScheduleWindow(p.at,now(),true))return false;auto fact=object({{"t","deck-transport"},{"deck",deck},{"peer",self},{"seq",++next},{"at",p.at},{"loadPeer",load["peer"]},{"loadSeq",load["seq"]},{"pos",p.position},{"rate",p.rate},{"playing",p.playing},{"launch",p.launch},{"seamless",p.seamless},{"ramp",p.ramp},{"slide",p.slide}});if(!sameLoad(load,fact))return false;facts.add(fact);}
    if(!applyTransportPlan(facts))return false;
    for(const auto& peer:compatible)sendTo(peer,object({{"t","deck-plan"},{"facts",facts}}));notify();return true;
}
bool SharedSession::syncPlan(int deck,const juce::var& input){
    const auto* rows=input.getArray();if(!rows||rows->isEmpty()||rows->size()>2)return false;std::vector<SyncPlacement> plan;
    for(const auto& row:*rows){
        for(const auto* key:{"deck","at","pos","rate"})if(!eventNumber(row[key])||!std::isfinite(static_cast<double>(row[key])))return false;
        const double id=row["deck"];if(id!=deck)return false;
        for(const auto* key:{"playing","launch","seamless","ramp"})if(!row[key].isBool())return false;
        const auto stage=row["slide"];if(!stage.isVoid()&&(!eventNumber(stage)||!std::isfinite(static_cast<double>(stage))||static_cast<double>(stage)<0||static_cast<double>(stage)>2||std::floor(static_cast<double>(stage))!=static_cast<double>(stage)))return false;
        plan.push_back({deck,row["at"],row["pos"],row["rate"],row["playing"],row["launch"],row["seamless"],row["ramp"],stage.isVoid()?0:static_cast<int>(stage)});
    }return syncPlan(deck,plan);
}
bool SharedSession::retransmitSyncPlan(const juce::var& facts){
    if(!enabled||!validTransportPlan(facts))return false;
    for(const auto& fact:*facts.getArray())if(fact["peer"].toString()!=self||static_cast<juce::int64>(fact["seq"])>sequence)return false;
    for(const auto& peer:compatible)sendTo(peer,object({{"t","deck-plan"},{"facts",facts}}));return true;
}
bool SharedSession::loop(int deck,const juce::var& state,const juce::var& placement,std::optional<double> at,const juce::var& retireTargets){
    if(!enabled||!clock.synced()||!validLoopState(state))return false;
    const auto loaded=timelines.load(deck);auto fact=state.clone();auto* o=fact.getDynamicObject();
    o->setProperty("t","deck-loop");o->setProperty("deck",deck);o->setProperty("loadPeer",loaded["peer"]);o->setProperty("loadSeq",loaded["seq"]);o->setProperty("peer",self);o->setProperty("seq",sequence+1);o->setProperty("at",at.value_or(now()+clock.horizon()));o->setProperty("placement",placement.clone());o->removeProperty("retireTargets");o->removeProperty("retiredThrough");if(!retireTargets.isVoid())o->setProperty("retireTargets",retireTargets.clone());
    if(!validDeckFact(fact)||!sameLoad(loaded,fact)||!withinScheduleWindow(fact["at"],now(),true))return false;
    timelines.advance(now());const auto result=timelines.ingest(fact);
    if(result==DeckTimeline::Result::invalid||result==DeckTimeline::Result::duplicate){error("Shared loop metadata limit reached");return false;}
    ++sequence;if(deckApplied)deckApplied(deck,timelines.load(deck),timelines.transport(deck),true);
    if(placement.isObject())projectMasterFrom(fact);
    for(const auto& peer:compatible)sendTo(peer,fact);notify();return true;
}
std::optional<bool> SharedSession::cancelQueued(int deck,double pos,double rate,bool seamless,bool ramp){
    if(!enabled||!clock.synced())return false;const double at=now();const auto targets=timelines.pendingRetirements(deck,at);if(targets.isEmpty())return {};
    auto state=timelines.loopAt(deck,at);if(!validLoopState(state))state=defaultLoopState();
    const auto landing=object({{"pos",pos},{"rate",rate},{"playing",false},{"launch",true},{"seamless",seamless},{"ramp",ramp}});
    const bool ok=loop(deck,state,landing,at,targets);if(!ok)error("Queued action could not be retired; no partial cancellation was applied");return ok;
}
bool SharedSession::jog(int deck,juce::int64 gesture,double startAt,bool active,bool scratch,double hand,bool deadStop,double pos,double posAt,double rate,bool playing){
    if(!enabled||(active&&!clock.synced()))return false;const auto loaded=timelines.load(deck);
    startAt=std::round(startAt*1000.)/1000.;
    const auto fact=object({{"t","deck-jog"},{"deck",deck},{"loadPeer",loaded["peer"]},{"loadSeq",loaded["seq"]},{"peer",self},{"seq",sequence+1},{"gesture",gesture},{"startAt",startAt},{"at",now()},{"active",active},{"scratch",scratch},{"hand",hand},{"deadStop",deadStop},{"pos",pos},{"posAt",posAt},{"rate",rate},{"playing",playing}});
    if(!validJogFact(fact)||!jogFitsLoad(loaded,fact)||jogs.ingest(fact)!=JogJournal::Result::retained)return false;
    ++sequence;if(jogApplied)jogApplied(deck);for(const auto& peer:compatible)sendTo(peer,fact);return true;
}
bool SharedSession::editGrid(int deck,const juce::var& patch,std::optional<double> at){if(!enabled||!clock.synced()||!validGridPatch(patch))return false;const auto load=timelines.load(deck);const auto fact=object({{"t","grid-edit"},{"deck",deck},{"loadPeer",load["peer"]},{"loadSeq",load["seq"]},{"peer",self},{"seq",sequence+1},{"at",at.value_or(now())},{"grid",patch}});if(!validGridFact(fact)||!gridFitsLoad(load,fact))return false;if(grids.ingest(fact)!=GridJournal::Result::retained){error("Shared grid metadata limit reached");return false;}++sequence;if(gridApplied)gridApplied(deck);for(const auto& peer:compatible)sendTo(peer,fact);notify();return true;}
bool SharedSession::retransmitGrid(const juce::var& fact){if(!enabled||!validGridFact(fact))return false;applyGridFact(fact);for(const auto& peer:compatible)sendTo(peer,fact);return true;}
bool SharedSession::retransmitJog(const juce::var& fact){
    if(!enabled||!validJogFact(fact)||fact["peer"].toString()!=self||static_cast<juce::int64>(fact["seq"])>sequence)return false;
    for(const auto& peer:compatible)sendTo(peer,fact);return true;
}
bool SharedSession::retransmitCue(const juce::var& fact){
    // Retransmission preserves immutable author stamps; it never authors a new edit.
    if(!enabled||!validCueFact(fact)||fact["peer"].toString()!=self||static_cast<juce::int64>(fact["seq"])>sequence)return false;
    for(const auto& peer:compatible)sendTo(peer,fact);return true;
}
bool SharedSession::editCue(int deck,int slot,const juce::var& cue,std::optional<double> at){
    if(!enabled||!clock.synced())return false;const auto load=timelines.load(deck);
    const auto fact=object({{"t","cue-edit"},{"deck",deck},{"slot",slot},{"loadPeer",load["peer"]},{"loadSeq",load["seq"]},{"cue",cue},{"peer",self},{"seq",sequence+1},{"at",at.value_or(now())}});
    if(!validCueFact(fact)||!cueFitsLoad(load,fact))return false;
    if(cues.ingest(fact)!=CueJournal::Result::retained){error("Shared cue metadata limit reached");return false;}
    ++sequence;if(cuesApplied)cuesApplied(deck);for(const auto& peer:compatible)sendTo(peer,fact);notify();return true;
}
bool SharedSession::registerTrack(const juce::File& source,const juce::File& analysis,const juce::String& identity,const juce::String& analysisHash,const juce::String& requestId){return enabled&&bridge.send(object({{"t","track-register"},{"source",source.getFullPathName()},{"analysis",analysis.getFullPathName()},{"identity",identity},{"analysisHash",analysisHash},{"requestId",requestId}}));}
bool SharedSession::requestTrack(const juce::String& peer,const juce::String& identity,const juce::String& analysisHash){return enabled&&connected&&compatible.contains(peer)&&bridge.send(object({{"t","track-request"},{"peer",peer},{"identity",identity},{"analysisHash",analysisHash}}));}
bool SharedSession::retryTrack(const juce::String& peer,const juce::String& identity,const juce::String& analysisHash){return enabled&&connected&&compatible.contains(peer)&&bridge.send(object({{"t","track-retry"},{"peer",peer},{"identity",identity},{"analysisHash",analysisHash}}));}
bool SharedSession::releaseTrack(const juce::String& identity,const juce::String& analysisHash){return enabled&&bridge.send(object({{"t","track-release"},{"identity",identity},{"analysisHash",analysisHash}}));}
double SharedSession::controlLocalAt(double at){const auto local=localNow();const auto scheduled=clock.toLocal(at);if(local-scheduled>30){++lateControls;lateControlMaxMs=std::max(lateControlMaxMs,local-scheduled);}return std::min(std::max(scheduled,local),local+clock.horizon()+50);}
// Ordinary status views never clone musical histories or diagnostic snapshots.
juce::var SharedSession::connectionStatus()const{return object({{"phase",phase},{"room",room},{"peer",self},{"authority",authority},{"transportPath",connected?transportPath:"offline"},{"names",memberNames},{"peers",static_cast<int>(peers.size())},{"compatiblePeers",static_cast<int>(compatible.size())},{"legacyJogMode",hasLegacyJogPeer()}});}
juce::var SharedSession::performanceStatus()const{return object({{"phase",phase},{"peers",static_cast<int>(peers.size())},{"compatiblePeers",static_cast<int>(compatible.size())},{"transport",connected?(transportPath=="direct"?"Native direct peer":transportPath=="mixed"?"Mixed direct / application relay":"WebSocket application relay"):"offline"},{"clockSynced",connected&&clock.synced()},{"clockRole",connected?(authority==self?"authority":"follower"):"offline"},{"clockOffsetMs",connected&&clock.synced()?diagnosticNumber(clock.offset):juce::var{}},{"clockJitterMs",connected&&!clock.isHost&&clock.samples.size()>=2?diagnosticNumber(clock.jitter()):juce::var{}},{"roundTripMs",roundTrips.report()},{"roundTripScope","Recent ping/pong round trips across connected peers; includes remote processing"},{"freshControlLatenessMs",freshControlLateness.report()},{"latenessScope","Accepted new direct control winners only; excludes snapshot/repair age. Arrival after scheduled session timestamp, estimated by session clock."}});}
juce::var SharedSession::diagnostics()const{return object({{"followApplied",static_cast<juce::int64>(followAppliedCount)},{"followDeferred",static_cast<juce::int64>(followDeferredCount)},{"followTimer",followTimer.isTimerRunning()},{"nextAuthorSequence",sequence+1},{"networkProcessId",helperProcessId},{"networkWorkerRunning",bridge.running()},{"transportPath",connected?transportPath:"offline"},{"phase",phase},{"names",memberNames},{"room",room},{"peer",self},{"authority",authority},{"peers",static_cast<int>(peers.size())},{"compatiblePeers",static_cast<int>(compatible.size())},{"clockSynced",clock.synced()},{"clockSettled",clock.settled()},{"offsetMs",clock.offset},{"sessionNow",now()},{"rttMs",clockNumber(clock.rtt())},{"jitterMs",clock.jitter()},{"pendingMs",clock.pendingCorrectionMs()},{"controls",journal.current()},{"facts",journal.snapshot()},{"deckFacts",timelines.snapshot()},{"cueFacts",cues.snapshot()},{"jogFacts",jogs.snapshot()},{"gridFacts",grids.snapshot()},{"followFacts",follows.snapshot()},{"binaryFallbackMessages",static_cast<juce::int64>(binaryFallbackMessages)},{"receivedControls",static_cast<juce::int64>(receivedControls)},{"lateControls",static_cast<juce::int64>(lateControls)},{"lateControlMaxMs",lateControlMaxMs},{"farFutureDrops",static_cast<juce::int64>(farFutureDrops)}});}
}
