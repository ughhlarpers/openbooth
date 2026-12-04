#pragma once
// Native Booth integration; no changes to the engine's jog/inertia or servo math.
void Booth::publishSharedJog(size_t i,bool active,bool scratch,double hand,bool deadStop){
    if(!sharedTrackMode()||applyingShared)return;auto& local=localJog[i];auto& d=decks[i];
    if(!active){local.active=false;local.hand=0;local.scratch=scratch;local.pendingRelease=local.token!=0;}
    // A release is safe even while a new authority's clock is priming.
    // Its immutable gesture identity is already known; only the subsequent
    // musical landing requires a correlated shared clock.
    auto& runtime=sharedJog[i];
    if(!active&&runtime.active&&runtime.owner==shared->peerId()&&engine.running()&&d.engineReady){const auto s=engine.snapshot();runtime.active=false;runtime.settling=true;runtime.minAnchor=s.anchorSamples;runtime.minContext=s.servoLatest[i].contextSeconds;runtime.releasedMono=syzygy::LiveEngine::monoNs();runtime.anchor.reset();engine.send(syzygy::object({{"t","jog"},{"deck",static_cast<int>(i)},{"active",false},{"scratch",scratch},{"hand",0.},{"deadStop",deadStop}}));}
    if(!audioReady||!d.engineReady||!engine.renderClockReady()||(active&&!shared->clock.synced())||localPreparing[i]||installedAsset[i]!=assetKey(shared->timelines.load(static_cast<int>(i))))return;
    const auto now=syzygy::SharedSession::localNow();
    if(active&&!local.active){local.pendingRelease=false;local.token=shared->nextAuthorSequence();local.began=std::round(shared->now()*1000.)/1000.;}
    if(!local.token)return;local.active=active;local.scratch=scratch;local.hand=active?hand:0;
    const auto load=shared->timelines.load(static_cast<int>(i)),transport=shared->timelines.transportAt(static_cast<int>(i),shared->now());const auto winner=shared->jogs.winner(load,transport);
    if(active){const syzygy::EventStamp own{shared->peerId(),local.token,local.began};
        if(transport.isObject()&&!syzygy::newer(syzygy::eventStamp(transport),own))return;
        if(winner.isObject()&&winner["peer"].toString()!=shared->peerId()&&syzygy::newer(own,{winner["peer"].toString(),static_cast<int64>(winner["gesture"]),static_cast<double>(winner["startAt"])}))return;
    }
    const auto sample=engine.snapshot().servoLatest[i];double pos=d.currentPosition(),at=shared->now();
    if(sample.correlated&&sample.trackId==engine.expectedTrackId(i)){pos=sample.rawPosition;at=shared->clock.now(now+(sample.renderHostNs-engine.nowNs())*1e-6);}
    local.lastSent=now;
    if(shared->jog(static_cast<int>(i),local.token,local.began,active,scratch,local.hand,deadStop,pos,at,d.playbackRate,d.playing)){++jogStats[i].packets;local.pendingRelease=false;}
}
void Booth::applySharedJog(size_t i){
    if(!sharedTrackMode())return;auto& r=sharedJog[i];const auto load=shared->timelines.load(static_cast<int>(i));const auto scope=loadStamp(load);
    if(r.load!=scope){r={};r.load=scope;localJog[i]={};}
    if(!audioReady||!decks[i].engineReady||!engine.renderClockReady()||installedAsset[i]!=assetKey(load))return;
    const auto now=syzygy::SharedSession::localNow();const auto state=engine.snapshot();const int track=engine.expectedTrackId(i);const bool cold=r.track!=track;r.track=track;
    const auto fact=shared->jogs.winner(load,shared->timelines.transportAt(static_cast<int>(i),shared->now()));
    if(!fact.isObject()){
        if(r.active||r.settling){engine.send(syzygy::object({{"t","jog"},{"deck",static_cast<int>(i)},{"active",false},{"scratch",r.scratch},{"hand",0.},{"deadStop",true}}));ScopedValueSetter<bool> suppress(applyingShared,true);decks[i].jog.end(now,true);localJog[i].active=false;}
        r.active=r.settling=false;r.anchor.reset();r.pausedPlayhead.reset();r.token.clear();r.stamp.clear();localJog[i].pendingRelease=false;return;
    }
    const auto token=fact["peer"].toString()+":"+String(static_cast<int64>(fact["gesture"])),stamp=loadStamp(fact);
    if(!cold&&r.stamp==stamp)return;
    if(static_cast<bool>(fact["active"])&&!shared->clock.synced())return;
    const bool active=fact["active"],wasBusy=r.active||r.settling,wasActive=r.active;const bool changed=r.token!=token;const bool recovering=r.expired;
    r.token=token;r.stamp=stamp;r.owner=fact["peer"].toString();r.scratch=fact["scratch"];r.hand=fact["hand"];
    const bool holdingPausedPlatter=active&&r.scratch&&r.hand==0.&&!static_cast<bool>(fact["playing"]);
    if(changed||cold||!holdingPausedPlatter)r.pausedPlayhead.reset();
    if(changed||cold)r.anchor.reset();
    if(active&&shared->now()-static_cast<double>(fact["at"])>1000){
        if(wasBusy)engine.send(syzygy::object({{"t","jog"},{"deck",static_cast<int>(i)},{"active",false},{"scratch",r.scratch},{"hand",0.},{"deadStop",true}}));r.active=r.settling=false;r.expired=true;r.pausedPlayhead.reset();return;
    }
    r.lastPacket=now-std::max(0.,shared->now()-static_cast<double>(fact["at"]));r.expired=false;
    if(active){
        r.active=true;r.settling=false;r.anchor.reset();
        if((cold||recovering)&&r.owner!=shared->peerId()){
            const double speed=r.scratch?r.hand:(static_cast<bool>(fact["playing"])?static_cast<double>(fact["rate"])*(1+r.hand*.08):0.);
            double pos=static_cast<double>(fact["pos"])+jlimit(0.,.15,(shared->now()-static_cast<double>(fact["posAt"]))*1e-3)*speed;
            pos=syzygy::foldLoopPosition(pos,fact["rate"],shared->timelines.loopAt(static_cast<int>(i),shared->now()));pos=jlimit(0.,decks[i].wave.duration,pos);
            // Restore at the engine's processing point, without a musical
            // launch timestamp. Wall-time launch compensation shifts a held
            // checkpoint by the queued render lead. The ordered hand command
            // follows this restoration; shared transport timing is unchanged.
            if(holdingPausedPlatter){
                // Show the stationary checkpoint now and ignore the last pre-restore report.
                r.pausedPlayhead=PausedJogPlayhead{pos,track,state.positionReports,engine.nowNs()};
                decks[i].setPosition(pos);
            }
            engine.send(syzygy::object({{"t","transport"},{"deck",static_cast<int>(i)},{"pos",pos},{"rate",fact["rate"]},{"playing",fact["playing"]},{"immediate",true},{"seamless",false},{"ramp",false},{"releaseJog",true}}));++jogStats[i].checkpoints;
        }
        engine.send(syzygy::object({{"t","jog"},{"deck",static_cast<int>(i)},{"active",true},{"scratch",r.scratch},{"hand",r.hand},{"deadStop",false}}));
    }else {
        r.active=false;
        if(wasActive||(changed&&wasBusy)){r.settling=true;r.minAnchor=state.anchorSamples;r.minContext=state.servoLatest[i].contextSeconds;r.releasedMono=syzygy::LiveEngine::monoNs();r.anchor.reset();engine.send(syzygy::object({{"t","jog"},{"deck",static_cast<int>(i)},{"active",false},{"scratch",r.scratch},{"hand",0.},{"deadStop",fact["deadStop"]}}));}
    }
    ++jogStats[i].applied;displayAnchors[i].valid=false;if(getTimerInterval()!=16)startTimerHz(60);
}
void Booth::tickSharedJog(){
    const auto anchors=engine.takeAnchorSamples();
    if(!sharedTrackMode()){
        for(const auto& a:anchors)adoptSoloJogAnchor(a);
        for(size_t i=0;i<4;++i)if(sharedJog[i].active||sharedJog[i].settling){engine.send(syzygy::object({{"t","jog"},{"deck",static_cast<int>(i)},{"active",false},{"scratch",sharedJog[i].scratch},{"hand",0.},{"deadStop",true}}));ScopedValueSetter<bool> suppress(applyingShared,true);decks[i].jog.end(Time::getMillisecondCounterHiRes(),true);}sharedJog={};localJog={};return;
    }
    const auto now=syzygy::SharedSession::localNow();
    for(size_t i=0;i<4;++i){
        applySharedJog(i);auto& r=sharedJog[i];auto& local=localJog[i];
        if(local.pendingRelease&&!local.active&&shared->clock.synced())publishSharedJog(i,false,local.scratch,0.,local.scratch);
        if(local.active&&now-local.lastSent>=100)publishSharedJog(i,true,local.scratch,local.hand,false);
        if(r.active&&r.owner!=shared->peerId()&&now-r.lastPacket>1000){
            const auto state=engine.snapshot();r.active=false;r.settling=true;r.expired=true;r.minAnchor=state.anchorSamples;r.minContext=state.servoLatest[i].contextSeconds;r.releasedMono=syzygy::LiveEngine::monoNs();r.anchor.reset();r.pausedPlayhead.reset();++jogStats[i].expired;
            engine.send(syzygy::object({{"t","jog"},{"deck",static_cast<int>(i)},{"active",false},{"scratch",r.scratch},{"hand",0.},{"deadStop",true}}));
        }
    }
    for(const auto& a:anchors){auto& r=sharedJog[static_cast<size_t>(a.deck)];
        if(r.settling&&a.correlated&&a.trackId==engine.expectedTrackId(static_cast<size_t>(a.deck))&&a.sequence>r.minAnchor&&a.contextSeconds>=r.minContext&&a.receivedMonoNs>=r.releasedMono){r.anchor=a;}
        else ++jogStats[static_cast<size_t>(a.deck)].ignoredAnchors;
    }
    const auto state=engine.snapshot();
    for(size_t i=0;i<4;++i){auto& r=sharedJog[i];if(!r.settling||!r.anchor||!audioReady||!decks[i].engineReady||!shared->clock.synced())continue;const auto& a=*r.anchor;const auto& raw=state.servoLatest[i];
        if(decks[i].playing&&(raw.jogging||raw.contextSeconds<a.contextSeconds||raw.trackId!=a.trackId))continue;
        const bool own=r.owner==shared->peerId();const bool recover=!own&&shared->isAuthority()&&!shared->hasPeer(r.owner);
        if(!own&&!recover)continue;
        const auto fact=shared->jogs.winner(shared->timelines.load(static_cast<int>(i)),shared->timelines.transportAt(static_cast<int>(i),shared->now()));if(!fact.isObject()||fact["peer"].toString()+":"+String(static_cast<int64>(fact["gesture"]))!=r.token)continue;
        const double at=shared->now(),rendered=shared->clock.now(now+(a.renderHostNs-engine.nowNs())*1e-6);double pos=a.position;if(decks[i].playing)pos+=std::max(0.,at-rendered)*1e-3*decks[i].playbackRate;
        pos=syzygy::foldLoopPosition(pos,decks[i].playbackRate,shared->timelines.loopAt(static_cast<int>(i),at));pos=jlimit(0.,decks[i].wave.duration,pos);
        if(shared->transport(static_cast<int>(i),pos,decks[i].playbackRate,decks[i].playing,false,false,false,at)){++jogStats[i].landings;if(recover)++jogStats[i].recovered;applySharedJog(i);}
    }
}
void Booth::finishSharedJogForStop(){
    if(!sharedTrackMode()||!audioReady||!engine.running())return;const auto state=engine.snapshot();
    for(size_t i=0;i<4;++i){const auto& r=sharedJog[i];const auto& raw=state.servoLatest[i];if(!(r.active||r.settling)||r.owner!=shared->peerId()||!raw.correlated||raw.trackId!=engine.expectedTrackId(i))continue;
        const double at=shared->now(),rendered=shared->clock.now(syzygy::SharedSession::localNow()+(raw.renderHostNs-engine.nowNs())*1e-6);double pos=raw.rawPosition;if(decks[i].playing)pos+=std::max(0.,at-rendered)*1e-3*decks[i].playbackRate;
        pos=syzygy::foldLoopPosition(pos,decks[i].playbackRate,shared->timelines.loopAt(static_cast<int>(i),at));shared->transport(static_cast<int>(i),jlimit(0.,decks[i].wave.duration,pos),decks[i].playbackRate,decks[i].playing,false,false,false,at);
    }
}
var Booth::sharedJogDiagnostics()const{
    Array<var> rows;for(size_t i=0;i<4;++i){const auto& r=sharedJog[i];const auto& s=jogStats[i];rows.add(syzygy::object({{"owner",r.owner},{"token",r.token},{"active",r.active},{"settling",r.settling},{"expired",r.expired},{"hand",r.hand},{"scratch",r.scratch},{"localToken",localJog[i].token},{"localActive",localJog[i].active},{"releasePending",localJog[i].pendingRelease},{"packets",static_cast<int64>(s.packets)},{"applied",static_cast<int64>(s.applied)},{"landings",static_cast<int64>(s.landings)},{"timeouts",static_cast<int64>(s.expired)},{"recoveries",static_cast<int64>(s.recovered)},{"checkpoints",static_cast<int64>(s.checkpoints)},{"ignoredAnchors",static_cast<int64>(s.ignoredAnchors)}}));}return rows;
}
