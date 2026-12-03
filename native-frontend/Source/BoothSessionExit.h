#pragma once
// A manual room exit changes ownership of state, not the native audio graph.
// Already submitted musical commands keep their original native deadlines.
bool Booth::leaveShared(){
    if(cancelRoomEntry()){
        status.setText("Room preparation cancelled",dontSendNotification);
        refreshRoom();
        return true;
    }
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
    for(size_t i=0;i<4;++i){
        auto& d=decks[i];
        if(d.stagingReplacement||localPreparing[i]){
            if(cancelled[i])cancelled[i]->store(true);
            d.stagingReplacement=false;
            d.analysisInFlight=false;
            d.loadSource=File{};
        }
        soloImported[i]=true;soloImportAfter[i]=native;
    }
    sharedTracks=false;soloTimeline=std::move(imported);soloLoopStages=std::move(loops);soloProjectedAt={};
    const bool helperFailed=shared->connectionStatus()["phase"].toString()=="failed";
    shared->disconnect();sharedAssets.clear();publications.clear();requestedAssets.clear();localPreparing={};pendingSharedGrids={};sharedJog={};localJog={};
    if(helperFailed){
        const auto transfers=tempRoot.getChildFile("shared-transfers");
        if(transfers.isDirectory()&&!transfers.isSymbolicLink()){
            const auto quarantine=tempRoot.getChildFile("shared-transfers-failed-"+Uuid().toString());
            if(transfers.moveFileTo(quarantine))
                jobs.addJob(new Job([quarantine]{if(quarantine.isDirectory()&&!quarantine.isSymbolicLink())quarantine.deleteRecursively();}),true);
        }
    }
    {ScopedValueSetter<bool> suppress(applyingShared,true);for(auto& d:decks)if(!d.track)d.unload.onClick();}
    tickSoloSync();refreshSyncControls();fxGridSent=false;if(audioReady)startTimerHz(60);refreshRoom();status.setText("Offline Solo - playback retained",dontSendNotification);return true;
}

bool Booth::roomEntryAllowed(){
    if(shared&&shared->active()){status.setText("Leave the current room before opening another",dontSendNotification);return false;}
    for(const auto& d:decks)if(!d.analysisError.isEmpty()){status.setText("Track analysis failed - reload or unload that track before opening a room",dontSendNotification);return false;}
    for(const auto& d:decks)if(d.stagingReplacement){status.setText("Wait for the replacement track before opening a room",dontSendNotification);return false;}
    for(const auto& d:decks)if(d.analysisInFlight||d.pendingAnalysis){status.setText("Wait for analysis and pause to apply timing before opening a room",dontSendNotification);return false;}
    const double now=engine.nowNs()*1e-6;
    for(size_t i=0;i<4;++i)if(decks[i].playing||decks[i].queuedStart||pendingAudioPlays[i]||decks[i].jog.active()||decks[i].cueHeld||soloTimeline.pending(static_cast<int>(i),now)||!soloLoopStages[i].empty()){
        status.setText("Pause decks and cancel queued actions before opening a room",dontSendNotification);return false;
    }
    return true;
}

bool Booth::beginRoomSession(const var& request){
    for(size_t i=0;i<4;++i)cancelLoadPreflight(i);
    try{startShared(request);return true;}catch(const std::exception& e){leaveShared();status.setText("Session: "+String(e.what()),dontSendNotification);return false;}
}

bool Booth::enterRoom(const var& config){
    if(roomEntryPreparation){status.setText("Room tracks are already being prepared",dontSendNotification);return false;}
    if(!roomEntryAllowed())return false;
    auto request=config.clone();
    if(!request.isObject())return false;
    request.getDynamicObject()->setProperty("sharedTracks",true);
    std::array<std::shared_ptr<Track>,4> original;
    std::array<uint64_t,4> generations{};
    bool needsWave=false;
    for(size_t i=0;i<decks.size();++i){
        original[i]=decks[i].track;
        generations[i]=decks[i].generation;
        needsWave|=original[i]&&isM4aSource(original[i]->source);
    }
    if(!needsWave)return beginRoomSession(request);

    const auto cancel=roomEntryPreparation=std::make_shared<std::atomic_bool>(false);
    const auto temporary=tempRoot;
    status.setText("Preparing M4A tracks for the room...",dontSendNotification);
    refreshRoom();
    preparationJobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),request,cancel,temporary,original,generations]{
        std::array<std::shared_ptr<Track>,4> ready;
        String error;
        try{
            for(size_t i=0;i<original.size();++i){
                if(cancel->load())return;
                const auto& track=original[i];
                if(!track||!isM4aSource(track->source))continue;
                auto wave=syzygy::writeRoomWave(track->pcm,temporary,track->frames,track->sampleRate,track->channels,*cancel);
                auto converted=std::make_shared<Track>(*track);
                converted->pcmOwner=track->pcmOwner?track->pcmOwner:track;
                converted->sharedRecordFile=File{};
                adoptRoomWave(*converted,std::move(wave));
                ready[i]=std::move(converted);
            }
        }catch(const std::exception& e){error="Cannot prepare loaded M4A: "+String(e.what());}
        if(cancel->load())return;
        MessageManager::callAsync([safe,request,cancel,original,generations,ready,error]{
            if(!safe||safe->roomEntryPreparation!=cancel)return;
            safe->roomEntryPreparation.reset();
            const auto finishFailure=[&](const String& reason){
                safe->status.setText(reason,dontSendNotification);
                if(safe->roomWindow)safe->roomWindow->panel->showMessage(reason);
                safe->refreshRoom();
            };
            if(error.isNotEmpty()){finishFailure(error);return;}
            for(size_t i=0;i<original.size();++i){
                if(safe->decks[i].generation!=generations[i]||safe->decks[i].track!=original[i]){
                    finishFailure("A deck changed during room preparation. Open the room again.");
                    return;
                }
            }
            if(!safe->roomEntryAllowed()){finishFailure(safe->status.getText());return;}
            // Swap asset ownership only. The current deck controls and native
            // positions are the source of truth when the room seeds its state.
            for(size_t i=0;i<ready.size();++i)if(ready[i])safe->decks[i].track=ready[i];
            if(!safe->beginRoomSession(request)){
                for(size_t i=0;i<ready.size();++i)if(ready[i])safe->decks[i].track=original[i];
                finishFailure(safe->status.getText());
            }else safe->refreshRoom();
        });
    }),true);
    return true;
}
