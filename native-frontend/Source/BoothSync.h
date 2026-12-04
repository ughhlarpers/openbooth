#pragma once
// Native performance controls share the verified musical policy. Offline Solo
// needs only four private anchor lines; it never creates a room/helper process.
syzygy::SyncPolicy Booth::soloSyncState(){
    syzygy::SyncPolicy p;p.now=engine.nowNs()*1e-6;p.launchAt=p.now;p.horizon=syzygy::SessionClock{}.horizon();p.master=soloMaster;
    for(size_t i=0;i<4;++i){auto& d=decks[i];if(!soloTimeline.matches(static_cast<int>(i),d.generation)){soloTimeline.reset(static_cast<int>(i),d.generation,d.wave.position,rate[i].getValue());soloProjectedAt[i]=0;}
        const auto line=soloTimeline.at(static_cast<int>(i),p.now);auto& v=p.decks[i];v.loaded=d.track&&d.engineReady;v.playing=d.playing;v.sync=soloSyncOn[i];v.vinyl=d.vinyl.getToggleState();v.bpm=d.grid.value.bpm;v.origin=d.grid.value.origin;v.rate=d.playing?line.rate:d.playbackRate;v.anchorSession=line.at;v.anchorPosition=line.position;
        v.position=d.playing?syzygy::LocalSyncTimeline::position(line,p.now):d.wave.position;v.horizonPosition=d.playing?syzygy::LocalSyncTimeline::position(line,p.now+p.horizon):v.position;v.loadKey=std::to_string(d.generation);
        if(d.jog.active())v.position=position(i);
        if(const auto pending=soloTimeline.pending(static_cast<int>(i),p.now)){v.held=v.heldLocal=v.heldTransport=true;v.heldRate=pending->rate;for(const auto& row:soloLoopStages[i])if(row.first==pending->at&&row.second["placement"].isObject())v.heldTransport=false;}
    }return p;
}
std::optional<double> Booth::quantizedPlacementAt(const syzygy::SyncPolicy& policy,syzygy::LaunchQuantization mode)const{
    if(mode==syzygy::LaunchQuantization::off||policy.master<0||policy.master>=static_cast<int>(decks.size()))
        return policy.scheduleAt(mode);
    const auto i=static_cast<size_t>(policy.master);
    const auto& masterDeck=decks[i];
    const auto& grid=masterDeck.grid.value;
    // A jog or pending master event can change the path after this deadline
    // is authored. Use the established basis while that path is unsettled.
    if(!grid.variable||grid.beats.size()<2||!policy.decks[i].playing||policy.decks[i].held
        ||masterDeck.jog.active()||sharedJogBusy(i))return policy.scheduleAt(mode);
    std::optional<syzygy::SyncLoopBounds> loop;
    if(sharedTrackMode()){
        const auto latest=shared->timelines.loop(policy.master);
        if(latest.isObject()&&static_cast<double>(latest["at"])>policy.now)return policy.scheduleAt(mode);
        const auto current=shared->timelines.loopAt(policy.master,policy.now);
        if(static_cast<bool>(current["active"]))loop=syzygy::SyncLoopBounds{current["start"],current["end"]};
    }else{
        if(!soloLoopStages[i].empty())return policy.scheduleAt(mode);
        if(masterDeck.wave.loopActive)loop=syzygy::SyncLoopBounds{masterDeck.wave.loopStart,masterDeck.wave.loopEnd};
    }
    return policy.scheduleAt(mode,&grid,loop);
}
bool Booth::applySoloManual(size_t i,const syzygy::SyncPlacement& placement,const var& geometry){
    if(i>=4||sharedTrackMode()||!audioReady||!decks[i].engineReady||(!geometry.isVoid()&&!syzygy::validLoopState(geometry)))return false;
    tickSoloSync();const auto p=soloSyncState();auto candidate=soloTimeline;
    if(!candidate.schedule(static_cast<int>(i),decks[i].generation,{placement},p.now))return false;
    auto stages=soloLoopStages[i];const auto previousSize=stages.size();
    // A new manual placement replaces known playback intents. Independent
    // geometry-only edits imported from a room keep their original deadlines.
    stages.erase(std::remove_if(stages.begin(),stages.end(),[&](const auto& row){return row.first>p.now&&row.second["placement"].isObject();}),stages.end());
    auto current=decks[i].loopRecord();
    if(!geometry.isVoid()){
        auto next=geometry.clone();next.getDynamicObject()->setProperty("placement",syzygy::object({{"pos",placement.position},{"rate",placement.rate},{"playing",placement.playing}}));
        if(placement.at>p.now)stages.push_back({placement.at,next});else current=next;
    }
    if(stages.size()>1024)return false;
    std::stable_sort(stages.begin(),stages.end(),[](const auto& a,const auto& b){return a.first<b.first;});
    if(!geometry.isVoid()||stages.size()!=previousSize){
        const auto send=[&](double at,const var& loop){engine.command(syzygy::object({{"t","loop"},{"deck",static_cast<int>(i)},{"active",loop["active"]},{"startSec",loop["start"]},{"endSec",loop["end"]},{"at_ns",static_cast<int64>(std::llround(at*1e6))}}));};
        send(p.now,current);for(const auto& row:stages)send(row.first,row.second);
    }
    soloLoopStages[i]=std::move(stages);decks[i].applyLoopState(current);
    const bool ok=applySoloSync(i,{placement});
    if(ok){if(const auto master=p.automaticMaster(static_cast<int>(i),placement.playing))soloMaster=*master;refreshSyncControls();}
    return ok;
}
bool Booth::triggerSoloHot(size_t i,size_t slot){
    if(i>=4||sharedTrackMode())return false;auto& d=decks[i];if(slot>=8||!d.wave.hotCues[slot])return true;
    if(!audioReady||!d.engineReady){status.setText("Start audio and wait for the deck to finish buffering first.",dontSendNotification);return true;}
    const auto policy=soloSyncState();const bool quantized=d.quantize.getToggleState();const auto at=quantized?quantizedPlacementAt(policy,d.quantization().mode()):std::optional<double>(policy.launchAt);if(!at)return true;
    auto state=d.loopRecord();auto* o=state.getDynamicObject();o->setProperty("pending",var{});o->setProperty("active",d.hotLoopEnds[slot].has_value());
    const double target=*d.wave.hotCues[slot];if(d.hotLoopEnds[slot]){o->setProperty("hasLoop",true);o->setProperty("start",target);o->setProperty("end",*d.hotLoopEnds[slot]);o->setProperty("beats",d.grid.value.bpm>0?d.grid.value.beatAt(*d.hotLoopEnds[slot])-d.grid.value.beatAt(target):4.);}
    if(!applySoloManual(i,{static_cast<int>(i),*at,target,d.nominalRate,true,!quantized,quantized&&d.playing,false},state))status.setText("Hot cue could not be triggered",dontSendNotification);return true;
}
bool Booth::jumpDeck(size_t i,double beats){
    if(i>=4||!std::isfinite(beats)||!audioReady||!decks[i].engineReady||!decks[i].track)return false;auto& d=decks[i];const int deck=static_cast<int>(i);const bool session=sharedTrackMode();
    if(session&&(!shared->clock.synced()||!engine.renderClockReady()||localPreparing[i]||installedAsset[i]!=assetKey(shared->timelines.load(deck))))return false;
    if(!session)tickSoloSync();const auto policy=session?shared->syncState():std::optional<syzygy::SyncPolicy>(soloSyncState());if(!policy)return false;
    const auto& line=policy->decks[i];const bool quantized=line.playing&&d.quantize.getToggleState();const auto at=quantized?quantizedPlacementAt(*policy,d.quantization().jumpMode()):std::optional<double>(policy->launchAt);if(!at)return false;
    auto geometry=session?shared->timelines.loopAt(deck,policy->now).clone():d.loopRecord();if(!geometry.isObject())geometry=syzygy::defaultLoopState(d.loopBeats);
    const bool active=geometry["active"];const auto result=d.grid.value.jump(line.position,line.playing,line.rate,*at-policy->now,beats,active?std::optional<double>(geometry["start"]):std::nullopt,active?std::optional<double>(geometry["end"]):std::nullopt);if(!result)return false;
    if(result->loopEnd&&*result->loopEnd>d.wave.duration+1e-7){status.setText("Loop jump would go beyond the track.",dontSendNotification);return false;}
    if(result->loopStart){auto* o=geometry.getDynamicObject();o->setProperty("start",*result->loopStart);o->setProperty("end",std::min(d.wave.duration,*result->loopEnd));}
    const double target=active?result->position:jlimit(0.,d.wave.duration,result->position);const bool seamless=active||quantized;
    if(session){ScopedValueSetter<String> manual(localManualIntent,shared->peerId()+":"+String(shared->nextAuthorSequence()));const bool ok=shared->loop(deck,geometry,syzygy::object({{"pos",target},{"rate",d.nominalRate},{"playing",line.playing},{"launch",false},{"seamless",seamless},{"ramp",false}}),*at,shared->timelines.pendingRetirements(deck,policy->now));if(ok){d.jog.end(Time::getMillisecondCounterHiRes(),true);if(getTimerInterval()!=16)startTimerHz(60);}return ok;}
    return applySoloManual(i,{deck,*at,target,d.nominalRate,line.playing,false,seamless,false},geometry);
}
bool Booth::seekDeck(size_t i,double target){
    if(i>=4||!std::isfinite(target))return false;auto& d=decks[i];
    if(!audioReady||!d.engineReady||!d.track)return false;
    const bool session=sharedTrackMode();
    if(session&&(!shared->clock.synced()||!engine.renderClockReady()||localPreparing[i]||installedAsset[i]!=assetKey(shared->timelines.load(static_cast<int>(i)))))return false;
    const auto state=session?shared->syncState():std::optional<syzygy::SyncPolicy>(soloSyncState());if(!state)return false;
    const bool quantized=d.playing&&d.quantize.getToggleState();
    const auto at=quantized?quantizedPlacementAt(*state,d.quantization().mode()):std::optional<double>(state->launchAt);if(!at)return false;
    target=jlimit(0.,d.wave.duration,target);const double speed=d.nominalRate;
    if(session){
        const auto now=shared->now();auto loop=shared->timelines.loopAt(static_cast<int>(i),now);if(!loop.isObject())loop=syzygy::defaultLoopState(d.loopBeats);
        ScopedValueSetter<String> manual(localManualIntent,shared->peerId()+":"+String(shared->nextAuthorSequence()));
        const bool ok=shared->loop(static_cast<int>(i),loop,syzygy::object({{"pos",target},{"rate",speed},{"playing",d.playing},{"launch",!quantized},{"seamless",quantized},{"ramp",false}}),*at,shared->timelines.pendingRetirements(static_cast<int>(i),now));
        if(ok){d.jog.end(Time::getMillisecondCounterHiRes(),true);if(getTimerInterval()!=16)startTimerHz(60);}return ok;
    }
    // Local timeline and native queue share the same absolute timestamp. A
    // future seek never changes the displayed/audible playhead on submission.
    return applySoloManual(i,{static_cast<int>(i),*at,target,speed,d.playing,!quantized,quantized,false});
}
bool Booth::setDeckSync(size_t i,bool on){
    if(i>=4)return false;auto& d=decks[i];bool ok=!on||(audioReady&&d.engineReady&&d.track&&d.grid.value.bpm>0);
    if(ok&&!sharedTrackMode())soloDeferredFollow[i].reset();
    if(ok&&sharedTrackMode())ok=shared->setSync(static_cast<int>(i),on);
    else if(ok){soloSyncOn[i]=on;if(on){const auto p=soloSyncState();const auto plan=d.playing?p.align(static_cast<int>(i)):p.enableStopped(static_cast<int>(i));ok=plan.empty()||applySoloSync(i,plan);}}
    if(!ok)status.setText("SYNC needs a buffered track, a usable beatgrid and a ready session clock",dontSendNotification);refreshSyncControls();return ok;
}
bool Booth::setTempoMaster(size_t i){
    if(i>=4||!audioReady||!decks[i].engineReady||!(decks[i].grid.value.bpm>0))return false;
    if(sharedTrackMode()){const bool ok=shared->setSyncMaster(static_cast<int>(i));refreshSyncControls();return ok;}
    soloMaster=static_cast<int>(i);soloDeferredFollow={};const auto p=soloSyncState();followSoloTempo(i,{p.now,p.decks[i].rate,p.decks[i].rate});refreshSyncControls();return true;
}
bool Booth::applySoloSync(size_t i,const std::vector<syzygy::SyncPlacement>& requested){
    const auto plan=syzygy::nativeSyncStart(requested);
    if(i>=4||sharedTrackMode()||!audioReady||!decks[i].engineReady||plan.empty())return false;
    const auto p=soloSyncState();if(!soloTimeline.schedule(static_cast<int>(i),decks[i].generation,plan,p.now))return false;
    soloImported[i]=false;soloDeferredFollow[i].reset();decks[i].jog.end(Time::getMillisecondCounterHiRes(),true);
    for(const auto& event:plan){engine.command(syzygy::object({{"t","transport"},{"deck",static_cast<int>(i)},{"pos",event.position},{"rate",event.rate},{"playing",event.playing},{"immediate",event.launch},{"seamless",event.seamless},{"ramp",event.ramp},{"releaseJog",true},{"at_ns",static_cast<int64>(std::llround(event.at*1e6))}}));++transportCommands;}
    tickSoloSync();if(getTimerInterval()!=16)startTimerHz(60);refreshSyncControls();return true;
}
void Booth::followSoloTempo(size_t source,const syzygy::SyncFollowChange& change){
    auto p=soloSyncState();for(const auto& next:p.followers(static_cast<int>(source))){const auto i=static_cast<size_t>(next.deck);p=soloSyncState();
        if(const auto held=soloTimeline.pending(next.deck,p.now)){syzygy::SyncPendingAction pending;pending.transport=p.decks[i].heldTransport;pending.peer="solo";pending.sequence=soloTimeline.revision(next.deck);pending.loadKey=p.decks[i].loadKey;pending.placement=*held;const auto result=p.carry(next.deck,next.rate,pending,change,"solo");if(result.kind==syzygy::SyncCarryResult::Kind::deferred)soloDeferredFollow[i]=SoloDeferredFollow{result,source,p.decks[source].loadKey,next.rate};else if(!result.plan.empty())applySoloSync(i,result.plan);}
        else applySoloSync(i,{{next.deck,p.now,p.decks[i].position,next.rate,p.decks[i].playing}});
    }
}
void Booth::tickSoloSync(){
    if(sharedTrackMode()||!audioReady)return;const auto p=soloSyncState();for(size_t i=0;i<4;++i){auto& loops=soloLoopStages[i];bool geometryAdvanced=false;while(!loops.empty()&&loops.front().first<=p.now){const auto f=loops.front();engine.command(syzygy::object({{"t","loop"},{"deck",static_cast<int>(i)},{"active",f.second["active"]},{"startSec",f.second["start"]},{"endSec",f.second["end"]},{"at_ns",static_cast<int64>(std::llround(f.first*1e6))}}));decks[i].applyLoopState(f.second);loops.erase(loops.begin());geometryAdvanced=true;}
        // Posting the newly current geometry can replace an older native queue.
        // Re-submit retained future geometry with its original absolute times.
        if(geometryAdvanced)for(const auto& f:loops)engine.command(syzygy::object({{"t","loop"},{"deck",static_cast<int>(i)},{"active",f.second["active"]},{"startSec",f.second["start"]},{"endSec",f.second["end"]},{"at_ns",static_cast<int64>(std::llround(f.first*1e6))}}));
        if(!decks[i].engineReady||!soloTimeline.hasPlacement(static_cast<int>(i)))continue;const auto line=soloTimeline.at(static_cast<int>(i),p.now);if(soloProjectedAt[i]==line.at)continue;soloProjectedAt[i]=line.at;
        // Shared recovery republishes already-submitted placements when they
        // become due. Preserve that consumer on exit: a later nonseamless native
        // command can replace an earlier queued action. Keep the original stamp.
        if(soloImported[i]&&line.at>soloImportAfter[i]){engine.command(syzygy::object({{"t","transport"},{"deck",static_cast<int>(i)},{"pos",line.position},{"rate",line.rate},{"playing",line.playing},{"immediate",false},{"seamless",true},{"ramp",false},{"releaseJog",true},{"at_ns",static_cast<int64>(std::llround(line.at*1e6))}}));++transportCommands;}
        const double raw=syzygy::LocalSyncTimeline::position(line,p.now);auto& d=decks[i];d.playbackRate=line.rate;const auto loop=d.loopRecord();const double pos=syzygy::foldLoopPosition(raw,line.rate,loop);d.applyTransportState(pos,line.playing);d.nominalRate=soloTimeline.nominal(static_cast<int>(i),p.now);d.refreshMetadata();displayAnchors[i]={true,raw,line.playing?line.rate:0,engine.nowNs(),engine.snapshot().positionReports};if(static_cast<int>(i)==fx.source.getSelectedId()-1)sendFxGrid(pos);
    }
    for(size_t i=0;i<4;++i)if(soloDeferredFollow[i]&&p.now>=soloDeferredFollow[i]->result.dueAt){
        const auto pending=*soloDeferredFollow[i];soloDeferredFollow[i].reset();const auto current=soloSyncState();const auto leader=current.target(static_cast<int>(i),true);
        if(leader!=static_cast<int>(pending.source)||current.decks[pending.source].loadKey!=pending.sourceLoad)continue;
        const auto matched=syzygy::SyncPolicy::rateFor(current.decks[pending.source],current.decks[i]);if(!matched||std::abs((current.decks[i].rate<0?-1:1)* *matched-pending.wanted)>1e-8)continue;
        const auto plan=current.finishCarry(static_cast<int>(i),pending.result,"solo",soloTimeline.revision(static_cast<int>(i)));if(!plan.empty())applySoloSync(i,plan);
    }
}
void Booth::adoptSoloJogAnchor(const syzygy::NativeAnchorSample& a){
    const auto i=static_cast<size_t>(a.deck);if(sharedTrackMode()||i>=4||!a.correlated||!decks[i].engineReady||a.trackId!=engine.expectedTrackId(i))return;
    soloSyncState();const double now=engine.nowNs()*1e-6,at=a.renderHostNs*1e-6;if(soloTimeline.pending(a.deck,now)||at<=soloTimeline.at(a.deck,now).at)return;soloTimeline.schedule(a.deck,decks[i].generation,{{a.deck,at,a.position,decks[i].playbackRate,decks[i].playing}},now);soloProjectedAt[i]=at;
}
void Booth::cancelSoloSyncForJog(size_t i){
    if(sharedTrackMode()||!audioReady)return;const auto p=soloSyncState();if(!soloTimeline.pending(static_cast<int>(i),p.now))return;const double pos=syzygy::LocalSyncTimeline::position(soloTimeline.at(static_cast<int>(i),p.now),p.now),nominal=soloTimeline.nominal(static_cast<int>(i),p.now);auto& d=decks[i];soloImported[i]=false;d.playbackRate=d.nominalRate=nominal;
    soloTimeline.schedule(static_cast<int>(i),d.generation,{{static_cast<int>(i),p.now,pos,nominal,d.playing}},p.now);soloProjectedAt[i]=p.now;displayAnchors[i].valid=false;
    engine.command(syzygy::object({{"t","transport"},{"deck",static_cast<int>(i)},{"pos",pos},{"rate",nominal},{"playing",d.playing},{"immediate",true},{"seamless",false},{"ramp",false},{"releaseJog",true}}));++transportCommands;
}
void Booth::refreshSyncControls(){
    const bool session=sharedTrackMode();const auto now=engine.nowNs()*1e-6;
    for(size_t i=0;i<4;++i){bool queued=false;if(session){const auto at=shared->now();const auto current=shared->timelines.transportAt(static_cast<int>(i),at);if(!current.isObject()||!static_cast<bool>(current["playing"]))for(const auto& stage:shared->timelines.transportPlan(static_cast<int>(i),at))queued|=static_cast<double>(stage["at"])>at&&static_cast<bool>(stage["playing"]);}else if(!decks[i].playing)if(const auto pending=soloTimeline.pending(static_cast<int>(i),now))queued=pending->playing;decks[i].setQueuedStart(queued);}
    const int masterDeck=session?(shared->journal.winner("session.masterDeck").isObject()?static_cast<int>(shared->journal.winner("session.masterDeck")["value"]):0):soloMaster;
    for(size_t i=0;i<4;++i){auto& d=decks[i];const bool ready=audioReady&&d.engineReady&&d.track&&d.grid.value.bpm>0&&(!session||shared->clock.synced());const bool on=session?static_cast<double>(shared->journal.winner("deck"+String(static_cast<int>(i))+".syncOn")["value"])==1:soloSyncOn[i];d.syncButton.setToggleState(on,dontSendNotification);d.masterButton.setToggleState(static_cast<int>(i)==masterDeck&&d.track&&d.grid.value.bpm>0,dontSendNotification);d.syncButton.setEnabled(ready||(on&&(!session||shared->clock.synced())));d.masterButton.setEnabled(ready);
        double nominal=d.playbackRate;if(session){const auto latest=shared->timelines.transport(static_cast<int>(i));if(latest.isObject()&&static_cast<int>(latest["slide"])==2)nominal=latest["rate"];}
        else if(soloTimeline.matches(static_cast<int>(i),d.generation)&&soloTimeline.hasPlacement(static_cast<int>(i)))nominal=soloTimeline.nominal(static_cast<int>(i),now);
        if(d.nominalRate!=nominal){d.nominalRate=nominal;d.refreshMetadata();}rate[i].displayNominal(nominal);
    }
    refreshLibraryKey();
}
