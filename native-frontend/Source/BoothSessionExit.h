#pragma once
// A manual room exit changes ownership of state, not the native audio graph.
// Already submitted musical commands keep their original native deadlines.
bool Booth::leaveShared(){
    if(!shared||!shared->active())return true;
    for(size_t i=0;i<4;++i)cancelLoadPreflight(i);
    for(size_t i=0;i<4;++i)if(decks[i].jog.active()||sharedJogBusy(i)||decks[i].cueHeld){status.setText("Release the platter and CUE before leaving the room",dontSendNotification);return false;}
    const bool hasSharedLoads=std::any_of(decks.begin(),decks.end(),[this](const Deck& d){const auto i=static_cast<int>(&d-decks.data());return shared->timelines.load(i).isObject();});
    if(sharedTrackMode()&&hasSharedLoads&&audioReady&&!shared->clock.synced()){status.setText("Wait for the session clock, or stop audio before leaving",dontSendNotification);return false;}
    for(size_t i=0;i<4;++i)flushSharedGrid(i);
    const double local=syzygy::SharedSession::localNow(),session=shared->clock.now(local),native=engine.nowNs()*1e-6;
    auto imported=soloTimeline;std::array<std::vector<std::pair<double,var>>,4> loops;
    for(size_t i=0;i<4;++i){auto& d=decks[i];const int deck=static_cast<int>(i);const auto current=shared->timelines.transportAt(deck,session);syzygy::SyncPlacement base{deck,native,d.wave.position,d.nominalRate,false};std::vector<syzygy::SyncPlacement> future;
        if(d.track&&d.engineReady&&current.isObject()){
            const double speed=current["rate"];base.position=static_cast<double>(current["pos"])+(static_cast<bool>(current["playing"])?std::max(0.,session-static_cast<double>(current["at"]))*1e-3*speed:0.);base.rate=speed;base.playing=current["playing"];
            for(const auto& f:shared->timelines.transportPlan(deck,session))if(static_cast<double>(f["at"])>session)future.push_back({deck,native+shared->clock.toLocal(f["at"])-local,f["pos"],f["rate"],f["playing"],f["launch"],f["seamless"],f["ramp"],f["slide"]});
            for(const auto& f:shared->timelines.loopPlan(deck,session))if(static_cast<double>(f["at"])>session)loops[i].push_back({native+shared->clock.toLocal(f["at"])-local,f.clone()});
        }
        if(!imported.adopt(deck,d.generation,base,future)){status.setText("Cannot retain the current timeline while leaving",dontSendNotification);return false;}
    }
    // All imports validate before session ownership changes. Prepared tracks,
    // edited cue banks/grids, mixer/FX, recording and private CUE stay in place.
    const auto masterFact=shared->journal.winner("session.masterDeck");if(masterFact.isObject())soloMaster=static_cast<int>(masterFact["value"]);
    const auto bpmFact=shared->journal.winner("fx.bpm"),autoFact=shared->journal.winner("fx.automatic");if(bpmFact.isObject()&&autoFact.isObject()){const double origin=std::max(static_cast<double>(bpmFact["at"]),static_cast<double>(autoFact["at"]));manualFxOrigin=static_cast<int64>(std::llround((native+shared->clock.toLocal(origin)-local)*1e6));if(!manualFxOrigin)manualFxOrigin=1;}
    for(size_t i=0;i<4;++i){const auto syncFact=shared->journal.winner("deck"+String(static_cast<int>(i))+".syncOn");if(syncFact.isObject())soloSyncOn[i]=static_cast<double>(syncFact["value"])==1;const auto active=shared->timelines.loopAt(static_cast<int>(i),session);if(active.isObject())decks[i].applyLoopState(active);}
    ++sharedEpoch;for(auto& [key,asset]:sharedAssets)if(asset.cancel)asset.cancel->store(true);
    for(size_t i=0;i<4;++i){soloImported[i]=true;soloImportAfter[i]=native;}
    sharedTracks=false;soloTimeline=std::move(imported);soloLoopStages=std::move(loops);soloProjectedAt={};
    shared->disconnect();sharedAssets.clear();publications.clear();requestedAssets.clear();localPreparing={};pendingSharedGrids={};sharedJog={};localJog={};
    {ScopedValueSetter<bool> suppress(applyingShared,true);for(auto& d:decks)if(!d.track)d.unload.onClick();}
    tickSoloSync();refreshSyncControls();fxGridSent=false;if(audioReady)startTimerHz(60);status.setText("Offline Solo - playback retained",dontSendNotification);return true;
}

bool Booth::enterRoom(const var& config){
    if(shared&&shared->active()){status.setText("Leave the current room before opening another",dontSendNotification);return false;}
    for(const auto& d:decks)if(isM4aSource(d.track?d.track->source:File{})||isM4aSource(d.loadSource)){
        status.setText("Unload Solo M4A tracks before opening a room, then load them again in the room",dontSendNotification);return false;}
    for(const auto& d:decks)if(!d.analysisError.isEmpty()){status.setText("Track analysis failed - reload or unload that track before opening a room",dontSendNotification);return false;}
    for(const auto& d:decks)if(d.stagingSoloReplacement){status.setText("Wait for the replacement track before opening a room",dontSendNotification);return false;}
    for(const auto& d:decks)if(d.analysisInFlight||d.pendingAnalysis){status.setText("Wait for analysis and pause to apply timing before opening a room",dontSendNotification);return false;}
    const double now=engine.nowNs()*1e-6;
    for(size_t i=0;i<4;++i)if(decks[i].playing||decks[i].queuedStart||decks[i].jog.active()||decks[i].cueHeld||soloTimeline.pending(static_cast<int>(i),now)||!soloLoopStages[i].empty()){
        status.setText("Pause decks and cancel queued actions before opening a room",dontSendNotification);return false;
    }
    auto request=config.clone();if(!request.isObject())return false;request.getDynamicObject()->setProperty("sharedTracks",true);
    for(size_t i=0;i<4;++i)cancelLoadPreflight(i);
    try{startShared(request);return true;}catch(const std::exception& e){leaveShared();status.setText("Session: "+String(e.what()),dontSendNotification);return false;}
}
