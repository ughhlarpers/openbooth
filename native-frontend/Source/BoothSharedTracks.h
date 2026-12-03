#pragma once
// Definitions for the private native Booth, included after its declaration.
String Booth::assetKey(const var& load){const auto id=load["identity"].toString(),analysis=load["analysisHash"].toString();return id.length()==64&&analysis.length()==64?id+":"+analysis:String{};}
String Booth::loadStamp(const var& load){return load.isObject()?load["peer"].toString()+":"+String(static_cast<int64>(load["seq"])):String{};}
void Booth::publishSharedTrack(size_t i){
    if(!sharedTrackMode()||!decks[i].track)return;
    ++deckPublishCalls[i];
    const auto track=decks[i].track;const auto token=decks[i].generation,epoch=sharedEpoch;const auto grid=decks[i].grid.value;const auto point=decks[i].cuePoint,pos=decks[i].currentPosition(),speed=decks[i].playbackRate;const auto loop=decks[i].loopRecord();Array<var> cues;
    for(size_t slot=0;slot<8;++slot)if(decks[i].wave.hotCues[slot]){const auto color=decks[i].hotColors[slot];auto cue=syzygy::object({{"hotCue",static_cast<int>(slot+1)},{"timeSec",*decks[i].wave.hotCues[slot]},{"comment",decks[i].hotLabels[slot]},{"color",syzygy::object({{"r",static_cast<int>(color.getRed())},{"g",static_cast<int>(color.getGreen())},{"b",static_cast<int>(color.getBlue())}})}});if(decks[i].hotLoopEnds[slot])cue.getDynamicObject()->setProperty("loopTimeSec",*decks[i].hotLoopEnds[slot]);cues.add(cue);}
    const auto root=tempRoot;status.setText("Sharing track analysis...",dontSendNotification);
    preparationJobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),i,track,token,epoch,grid,cues,point,pos,speed,loop,root]{
        File file;String error;
        std::shared_ptr<Track> publication;
        try{syzygy::SharedAnalysis a;a.identity=track->identity;a.title=track->title.isEmpty()?track->source.getFileNameWithoutExtension():track->title;a.artist=track->artist;a.key=track->key;a.frames=track->frames;a.sampleRate=track->sampleRate;a.channels=track->channels;a.prepared=track->prepared;a.bpm=grid.bpm;a.origin=grid.origin;a.beats=grid.variable?grid.beats:std::vector<double>{};a.variable=grid.variable;a.hotCues=cues;a.bands=track->bands;a.rgb=track->rgb;
            const auto record=a.record();syzygy::SharedAnalysis::parse(record,a.identity);file=root.getNonexistentChildFile("shared-analysis",".json");syzygy::writeJson(file,record);if(file.getSize()>16*1024*1024)throw std::runtime_error("Shared analysis exceeds transfer limit");
            const auto hash=syzygy::fileHash(file);
            // Decks can share the decoded track after a transfer. Each published
            // revision owns its manifest and keeps the original audio alive.
            auto published=std::make_shared<Track>(*track);
            published->pcmOwner=track->pcmOwner?track->pcmOwner:track;
            published->sharedRecordFile=file;
            published->title=a.title;
            published->grid=grid;
            published->bpm=grid.bpm;
            published->firstBeat=grid.origin;
            published->hotCues=cues;
            published->analysisHash=hash;
            publication=std::move(published);
        }catch(const std::exception& e){error=e.what();if(file.existsAsFile())file.deleteFile();}
        MessageManager::callAsync([safe,i,publication=std::move(publication),token,epoch,point,pos,speed,loop,error]{
            if(!safe||!safe->sharedTrackMode()||safe->sharedEpoch!=epoch||safe->decks[i].generation!=token)return;
            if(!publication){safe->failedPreparation(i,"Cannot share analysis: "+error);return;}
            const auto& hash=publication->analysisHash;
            const auto key=publication->identity+":"+hash;auto& asset=safe->sharedAssets[key];if(!asset.owner){asset.source=publication->source;asset.analysis=publication->sharedRecordFile;asset.owner=publication;}
            safe->publications.push_back({i,token,key,safe->localLoadAt[i],point,pos,speed,loop});
            if(asset.registered||asset.received){safe->sharedTrackEvent(syzygy::object({{"t","track-registered"},{"identity",publication->identity},{"analysisHash",hash}}));return;}
            if(asset.registrationId.isNotEmpty())return;
            asset.registrationId=Uuid().toString();asset.registrationFailed=false;
            if(safe->registrationSourceForTest)safe->registrationSourceForTest(i,asset.source);
            if(!safe->shared->registerTrack(asset.source,asset.analysis,publication->identity,hash,asset.registrationId))safe->sharedTrackEvent(syzygy::object({{"t","track-error"},{"operation","register"},{"identity",publication->identity},{"analysisHash",hash},{"requestId",asset.registrationId},{"message","Cannot queue track registration"}}));
        });
    }),true);
}
void Booth::sharedTrackEvent(const var& event){
    const auto type=event["t"].toString(),key=event["identity"].toString()+":"+event["analysisHash"].toString();
    if(type=="track-progress"){
        if(!sharedTrackMode()||sharedAssets.find(key)!=sharedAssets.end())return;
        const auto request=requestedAssets.find(key);
        const auto percent=event["percent"];
        if(request==requestedAssets.end()||request->second!=event["from"].toString()
            ||!percent.isInt()||static_cast<int>(percent)<1||static_cast<int>(percent)>99)return;
        const auto label="Receiving shared track "+percent.toString()+"%";
        for(size_t i=0;i<decks.size();++i){
            const auto load=shared->timelines.load(static_cast<int>(i));
            auto& deck=decks[i];
            if(localPreparing[i]||deck.track||assetKey(load)!=key||loadStamp(load)!=desiredLoad[i])continue;
            deck.wave.status=label;
            deck.metadata.setText(label,dontSendNotification);
            deck.wave.repaint();
        }
        return;
    }
    if(observeSharedTrack)observeSharedTrack(event);
    if(type=="track-registered"){
        const auto it=sharedAssets.find(key);if(it==sharedAssets.end())return;auto& asset=it->second;const auto request=event["requestId"].toString();
        if(request.isNotEmpty()){if(request!=asset.registrationId)return;}else if(!asset.registered&&!asset.received)return;
        asset.registered=true;asset.registrationFailed=false;asset.registrationId.clear();const auto owner=asset.owner;
        auto pending=std::move(publications);publications.clear();
        for(const auto& p:pending){if(p.key!=key){publications.push_back(p);continue;}if(owner&&decks[p.deck].generation==p.generation){localPreparing[p.deck]=false;shared->loadTrack(static_cast<int>(p.deck),owner->identity,owner->duration,owner->analysisHash,p.at,p.cuePoint,p.loop);const auto active=shared->timelines.load(static_cast<int>(p.deck));if(active["peer"].toString()==shared->peerId()&&assetKey(active)==p.key&&static_cast<double>(active["at"])==p.at)shared->transport(static_cast<int>(p.deck),p.position,p.rate,false,false);}}
    }else if(type=="track-ready"){
        bool wanted=false;for(int i=0;i<4;++i)wanted|=assetKey(shared->timelines.load(i))==key;
        if(!wanted){requestedAssets.erase(key);shared->releaseTrack(event["identity"].toString(),event["analysisHash"].toString());return;}
        auto& asset=sharedAssets[key];asset.source=File(event["source"].toString());asset.analysis=File(event["analysis"].toString());asset.received=true;asset.failure.clear();requestedAssets.erase(key);
    }else if(type=="track-error"){
        const auto request=event["requestId"].toString();
        if(event["operation"].toString()=="register"&&request.isNotEmpty()){
            const auto it=sharedAssets.find(key);if(it==sharedAssets.end()||it->second.registrationId!=request)return;
            it->second.registrationId.clear();it->second.registrationFailed=true;
            auto pending=std::move(publications);publications.clear();std::vector<Publication> failed;
            for(const auto& p:pending){if(p.key!=key)publications.push_back(p);else failed.push_back(p);}
            for(const auto& p:failed)if(decks[p.deck].generation==p.generation)failedPreparation(p.deck,"Cannot share track: "+event["message"].toString());
        }else if(event["operation"].toString()=="receive"){
            const auto request=requestedAssets.find(key);if(request==requestedAssets.end()||request->second!=event["from"].toString())return;
            auto& asset=sharedAssets[key];if(asset.owner||asset.loading)return;asset.failure="Transfer failed: "+event["message"].toString();
        }else {status.setText("Shared track: "+event["message"].toString(),dontSendNotification);return;}
    }
    for(size_t i=0;i<4;++i)reconcileSharedDeck(i);releaseUnusedSharedAssets();
}
void Booth::reconcileSharedDeck(size_t i){
    if(!sharedTrackMode())return;const auto load=shared->timelines.load(static_cast<int>(i));if(!load.isObject())return;
    const auto stamp=loadStamp(load),key=assetKey(load);
    if(localPreparing[i]){
        if(load["peer"].toString()!=shared->peerId()&&static_cast<double>(load["at"])>localLoadAt[i])localPreparing[i]=false;else return;
    }
    if(desiredLoad[i]!=stamp){
        desiredLoad[i]=stamp;cueProjection[i].clear();gridProjection[i].clear();pendingSharedGrids[i].reset();resetSharedServo(i);installedAsset[i].clear();appliedTransport[i].clear();submittedTransports[i].clear();submittedLoops[i].clear();loopProjection[i].clear();if(cancelled[i])cancelled[i]->store(true);
        decks[i].jog.end(Time::getMillisecondCounterHiRes(),true);ScopedValueSetter<bool> applying(applyingShared,true);decks[i].unload.onClick();displayAnchors[i].valid=false;
        if(!key.isEmpty()){decks[i].wave.status="Receiving shared track...";decks[i].metadata.setText("Shared track preparing",dontSendNotification);decks[i].repaint();}
    }
    if(load["identity"].toString().isEmpty()){releaseUnusedSharedAssets();return;}
    if(key.isEmpty()){status.setText("Shared track has no usable analysis revision",dontSendNotification);return;}
    const auto found=sharedAssets.find(key);
    if(found==sharedAssets.end()){
        const auto peers=shared->compatiblePeerIds();if(peers.isEmpty())return;
        const auto previous=requestedAssets.find(key);if(previous!=requestedAssets.end()&&peers.contains(previous->second))return;
        const auto origin=load["peer"].toString();const auto provider=peers.contains(origin)?origin:peers[0];if(shared->requestTrack(provider,load["identity"].toString(),load["analysisHash"].toString())){requestedAssets[key]=provider;if(receiveRequestForTest)receiveRequestForTest(syzygy::object({{"deck",static_cast<int>(i)},{"peer",provider},{"identity",load["identity"]},{"analysisHash",load["analysisHash"]}}));}return;
    }
    auto& asset=found->second;if(!asset.failure.isEmpty()){auto& d=decks[i];d.wave.status=asset.failure;d.metadata.setText("Shared track unavailable",dontSendNotification);d.metadata.setTooltip(asset.failure);d.showTransferRetry(true);d.repaint();return;}
    if(asset.owner){
        if(installedAsset[i]!=key||decks[i].track!=asset.owner){installedAsset[i]=key;appliedTransport[i].clear();submittedTransports[i].clear();submittedLoops[i].clear();loopProjection[i].clear();decks[i].show(asset.owner);cueProjection[i].clear();gridProjection[i].clear();decks[i].engineReady=false;if(audioReady)upload(i);}
        applySharedCues(i);applySharedGrid(i);applySharedTransport(i);return;
    }
    auto& deck=decks[i];
    const String label="Preparing shared track...";
    if(!deck.track&&deck.wave.status!=label){
        deck.wave.status=label;
        deck.metadata.setText(label,dontSendNotification);
        deck.wave.repaint();
    }
    if(asset.loading)return;asset.loading=true;asset.cancel=std::make_shared<std::atomic_bool>(false);
    const auto cancel=asset.cancel;auto source=asset.source;const auto analysis=asset.analysis,root=tempRoot;const auto epoch=sharedEpoch;std::shared_ptr<std::atomic_bool> preparationGate;
    if(sharedPreparationForTest)sharedPreparationForTest(i,source,preparationGate);const auto shutdown=closing;
    preparationJobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),key,cancel,source,analysis,epoch,root,preparationGate,shutdown]{
        while(preparationGate&&!preparationGate->load()&&!shutdown->load())Thread::sleep(1);
        std::shared_ptr<Track> track;String error;File privateAudio;
        try{if(cancel->load())throw std::runtime_error("Shared load cancelled");if(!analysis.existsAsFile()||analysis.getSize()>16*1024*1024||syzygy::fileHash(analysis)!=key.substring(65))throw std::runtime_error("Shared analysis file changed");
            auto parsed=syzygy::SharedAnalysis::parse(syzygy::readJson(analysis),key.substring(0,64));
            privateAudio=root.getNonexistentChildFile("shared-audio",source.getFileExtension());if(!source.copyFileTo(privateAudio))throw std::runtime_error("Cannot retain received audio");
            track=loadTrack(privateAudio,root,cancel,{},std::move(parsed));track->ownsSource=true;track->analysisHash=key.substring(65);
        }catch(const std::exception& e){error=e.what();if(privateAudio.existsAsFile()&&!track)privateAudio.deleteFile();}
        MessageManager::callAsync([safe,key,epoch,track,error,cancel]{
            if(safe&&safe->sharedPreparationForTest)++safe->sharedPreparationCallbacksForTest;
            if(!safe||safe->sharedEpoch!=epoch||!safe->sharedTrackMode())return;const auto it=safe->sharedAssets.find(key);if(it==safe->sharedAssets.end()||it->second.cancel!=cancel||cancel->load())return;it->second.loading=false;
            if(track)it->second.owner=track;else it->second.failure="Shared preparation failed: "+error;
            for(size_t d=0;d<4;++d)safe->reconcileSharedDeck(d);safe->releaseUnusedSharedAssets();
        });
    }),true);
}
bool Booth::retrySharedTrack(size_t i){
    if(i>=4||!sharedTrackMode()||localPreparing[i])return false;const auto load=shared->timelines.load(static_cast<int>(i));const auto key=assetKey(load);auto found=sharedAssets.find(key);
    if(key.isEmpty()||found==sharedAssets.end()||found->second.failure.isEmpty()||found->second.owner||found->second.loading)return false;
    const auto peers=shared->compatiblePeerIds();if(peers.isEmpty()){status.setText("Waiting for a DJ who has this track",dontSendNotification);return false;}
    const auto previous=requestedAssets.find(key);const auto origin=load["peer"].toString();const auto provider=previous!=requestedAssets.end()&&peers.contains(previous->second)?previous->second:peers.contains(origin)?origin:peers[0];
    if(found->second.cancel)found->second.cancel->store(true);sharedAssets.erase(found);requestedAssets[key]=provider;
    if(!shared->retryTrack(provider,load["identity"].toString(),load["analysisHash"].toString())){sharedAssets[key].failure="Cannot queue transfer retry";for(size_t d=0;d<4;++d)reconcileSharedDeck(d);return false;}
    for(size_t d=0;d<4;++d)if(assetKey(shared->timelines.load(static_cast<int>(d)))==key){decks[d].showTransferRetry(false);decks[d].wave.status="Retrying shared track...";decks[d].metadata.setText("Receiving shared track",dontSendNotification);decks[d].metadata.setTooltip({});decks[d].repaint();}
    return true;
}
void Booth::publishSharedLoop(size_t i,const String& kind){
    if(!sharedTrackMode())return;auto& d=decks[i];const int deck=static_cast<int>(i);const auto load=shared->timelines.load(deck);
    const auto restore=[&]{const auto current=shared->timelines.loop(deck);d.applyLoopState(current.isObject()?current:syzygy::defaultLoopState(d.loopBeats));loopProjection[i]=loadStamp(current);};
    if(!audioReady||!d.engineReady||!engine.renderClockReady()||!shared->clock.synced()||localPreparing[i]||installedAsset[i]!=assetKey(load)){restore();status.setText("Wait for shared track, audio and clock readiness before editing loops",dontSendNotification);return;}
    if(kind=="adjust"&&sharedJogBusy(i)){restore();status.setText("Release the platter before adjusting a loop boundary",dontSendNotification);return;}
    const double at=shared->now()+shared->clock.horizon();auto state=d.loopRecord();const auto old=shared->timelines.loopAt(deck,at),transport=shared->timelines.transportAt(deck,at);var placement;
    const double speed=transport.isObject()?static_cast<double>(transport["rate"]):d.playbackRate;const bool running=transport.isObject()?static_cast<bool>(transport["playing"]):d.playing;
    double raw=transport.isObject()?static_cast<double>(transport["pos"]):d.currentPosition();if(running&&transport.isObject())raw+=std::max(0.,at-static_cast<double>(transport["at"]))*1e-3*speed;
    if((kind=="auto"||kind=="beat")&&static_cast<bool>(state["active"])){
        const double projected=sharedJogBusy(i)?d.currentPosition()+(running?(at-shared->now())*1e-3*speed:0.):syzygy::foldLoopPosition(raw,speed,old);const double start=d.beatLoopStartAt(projected,d.loopBeats,kind=="beat");const auto end=d.loopEndAt(start,d.loopBeats);
        if(!end){restore();return;}
        state.getDynamicObject()->setProperty("start",start);state.getDynamicObject()->setProperty("end",*end);
    }
    const bool wasActive=old.isObject()&&static_cast<bool>(old["active"]);
    if(wasActive&&!sharedJogBusy(i)&&!static_cast<bool>(state["active"])&&((speed>=0&&raw>=static_cast<double>(old["end"]))||(speed<0&&raw<static_cast<double>(old["start"]))))placement=syzygy::object({{"pos",syzygy::foldLoopPosition(raw,speed,old)},{"rate",speed},{"playing",running}});
    if(kind=="adjust"&&wasActive&&running){
        double landing=syzygy::foldLoopPosition(raw,speed,old);const double start=state["start"],end=state["end"];
        if(speed>=0){if(landing>=end)landing=start;}else if(landing<start||landing>=end)landing=end-.0001;
        placement=syzygy::object({{"pos",jlimit(0.,d.wave.duration,landing)},{"rate",speed},{"playing",running}});
    }
    if(!shared->loop(deck,state,placement,at))status.setText("Shared loop edit could not be applied",dontSendNotification);restore();
}
bool Booth::triggerSharedHot(size_t i,size_t slot){
    if(!sharedTrackMode())return false;auto& d=decks[i];const auto load=shared->timelines.load(static_cast<int>(i));
    if(slot>=8||!d.wave.hotCues[slot])return true;
    if(!audioReady||!d.engineReady||!engine.renderClockReady()||!shared->clock.synced()||localPreparing[i]||installedAsset[i]!=assetKey(load)){status.setText("Wait for shared track and clock readiness",dontSendNotification);return true;}
    const auto policy=shared->syncState();if(!policy)return true;
    const bool quantized=d.quantize.getToggleState();const auto at=quantized?quantizedPlacementAt(*policy,d.quantization().mode()):std::optional<double>(policy->launchAt);if(!at)return true;
    // Journal views share var storage. Edit a detached value, never a retained
    // winning fact: doing so would change the current loop before the deadline.
    auto state=shared->timelines.loopAt(static_cast<int>(i),policy->now).clone();if(!state.isObject())state=syzygy::defaultLoopState(d.loopBeats);
    auto* o=state.getDynamicObject();o->setProperty("pending",var{});o->setProperty("active",d.hotLoopEnds[slot].has_value());
    const double target=*d.wave.hotCues[slot];if(d.hotLoopEnds[slot]){o->setProperty("hasLoop",true);o->setProperty("start",target);o->setProperty("end",*d.hotLoopEnds[slot]);o->setProperty("beats",d.grid.value.bpm>0?d.grid.value.beatAt(*d.hotLoopEnds[slot])-d.grid.value.beatAt(target):4.);}
    // Geometry and resolved target travel in one immutable fact. Metadata may
    // arrive independently; the receiving transport never re-reads a cue slot.
    ScopedValueSetter<String> manual(localManualIntent,shared->peerId()+":"+String(shared->nextAuthorSequence()));
    if(!shared->loop(static_cast<int>(i),state,syzygy::object({{"pos",target},{"rate",d.nominalRate},{"playing",true},{"launch",!quantized},{"seamless",quantized&&d.playing},{"ramp",false}}),*at,shared->timelines.pendingRetirements(static_cast<int>(i),policy->now)))status.setText("Shared hot cue could not be triggered",dontSendNotification);
    else {d.jog.end(Time::getMillisecondCounterHiRes(),true);if(getTimerInterval()!=16)startTimerHz(60);}
    return true;
}
void Booth::applySharedTransport(size_t i,bool repair){
    if(!sharedTrackMode()||!audioReady||!decks[i].engineReady||!shared->clock.synced()||!engine.renderClockReady())return;
    const int deck=static_cast<int>(i);const auto load=shared->timelines.load(deck);if(installedAsset[i]!=assetKey(load))return;
    const auto local=syzygy::SharedSession::localNow();const double session=shared->clock.now(local);const auto nativeNow=engine.nowNs();
    auto transports=shared->timelines.transportPlan(deck,session),loops=shared->timelines.loopPlan(deck,session);
    const auto desired=shared->timelines.loop(deck);const auto desiredStamp=loadStamp(desired);
    if(loopProjection[i]!=desiredStamp){decks[i].applyLoopState(desired.isObject()?desired:syzygy::defaultLoopState(decks[i].loopBeats));loopProjection[i]=desiredStamp;}
    const auto trim=[session](Array<var>& rows){int current=-1;for(int n=0;n<rows.size();++n)if(static_cast<double>(rows[n]["at"])<=session)current=n;if(current>0)rows.removeRange(0,current);};
    trim(submittedTransports[i]);trim(submittedLoops[i]);
    const auto identical=[](const Array<var>& a,const Array<var>& b){if(a.size()!=b.size())return false;for(int n=0;n<a.size();++n)if(loadStamp(a[n])!=loadStamp(b[n]))return false;return true;};
    const auto activeLoop=shared->timelines.loopAt(deck,session);const auto active=shared->timelines.transportAt(deck,session);const auto hand=shared->jogs.winner(load,active);
    const bool cold=submittedTransports[i].isEmpty();const bool coldHand=cold&&hand.isObject()&&static_cast<bool>(hand["active"])&&session-static_cast<double>(hand["at"])<=1000;const bool handTransition=sharedJogBusy(i)&&active.isObject()&&loadStamp(active)!=appliedTransport[i];const bool postTransport=repair||handTransition||!identical(transports,submittedTransports[i]);const bool postLoop=cold||repair||!identical(loops,submittedLoops[i]);
    struct Pending{int64 at;int priority;var command;};std::vector<Pending> pending;
    if(postLoop){
        bool current=false;for(const auto& fact:loops){const double at=fact["at"];const bool future=at>session;current|=!future;
            const auto mapped=static_cast<int64>(std::round(static_cast<long double>(nativeNow)+(static_cast<long double>(shared->clock.toLocal(at))-local)*1000000.L));const auto nativeAt=mapped<0?nativeNow:mapped;
            pending.push_back({nativeAt,0,syzygy::object({{"t","loop"},{"deck",deck},{"active",fact["active"]},{"startSec",fact["start"]},{"endSec",fact["end"]},{"at_ns",nativeAt}})});
        }
        if(!current)pending.push_back({nativeNow,0,syzygy::object({{"t","loop"},{"deck",deck},{"active",false},{"startSec",0.},{"endSec",0.},{"at_ns",nativeNow}})});
    }
    Array<var> postedTransports;
    if(postTransport)for(const auto& fact:transports){
        auto command=syzygy::nativeTransport(fact,shared->peerId(),shared->clock.toLocal(fact["at"]),local,nativeNow);if(!command.isObject())continue;auto* o=command.getDynamicObject();
        const bool current=static_cast<double>(fact["at"])<=session;const bool fresh=current&&!repair&&loadStamp(fact)==localManualIntent;
        // The engine releases jog on receipt, even for a future transport.
        // Hold that command here while a hand is live; retain its original
        // mapped timestamp when it becomes due so native lateness compensation
        // still advances the same musical line.
        if(current&&coldHand){postedTransports.add(fact);continue;}
        if(!current&&sharedJogBusy(i))continue;
        // A shared source launch starts on the first available render quantum.
        // Advance its playhead by any elapsed time on the session timeline.
        if(!fresh||syzygy::EngineFileHost::sourceOnly)o->setProperty("immediate",false);
        bool alreadySubmitted=false;for(const auto& prior:submittedTransports[i])alreadySubmitted|=loadStamp(prior)==loadStamp(fact);
        if(current&&alreadySubmitted&&sharedJogBusy(i)&&loadStamp(fact)==appliedTransport[i]&&!repair){postedTransports.add(fact);continue;}
        if(current&&!cold&&!fresh&&alreadySubmitted){o->setProperty("seamless",true);o->setProperty("ramp",false);}
        if(static_cast<int64>(command["at_ns"])<0){
            // Preserve the unfolded raw line on cold loop recovery, including
            // raw positions beyond the source duration. Geometry is posted first.
            double landing=fact["pos"];if(static_cast<bool>(fact["playing"]))landing+=std::max(0.,session-static_cast<double>(fact["at"]))*1e-3*static_cast<double>(fact["rate"]);
            const bool looping=current&&activeLoop.isObject()&&static_cast<bool>(activeLoop["active"]);
            o->setProperty("pos",looping?landing:jlimit(0.,decks[i].wave.duration,landing));o->setProperty("at_ns",nativeNow);o->setProperty("immediate",false);o->setProperty("seamless",false);
        }
        if(repair){o->setProperty("immediate",false);o->setProperty("seamless",false);o->setProperty("ramp",false);}
        pending.push_back({static_cast<int64>(command["at_ns"]),1,command});postedTransports.add(fact);
    }
    std::stable_sort(pending.begin(),pending.end(),[](const auto& a,const auto& b){return a.at!=b.at?a.at<b.at:a.priority<b.priority;});
    // Current geometry must already exist when an old raw transport anchor is
    // restored. Past anchors keep their timestamp for engine late compensation.
    if(cold&&postLoop){for(auto it=pending.begin();it!=pending.end();)if(it->priority==0&&it->at<=nativeNow){engine.command(it->command);it=pending.erase(it);}else ++it;}
    for(const auto& p:pending){engine.command(p.command);if(p.priority==1)++transportCommands;}
    if(postTransport)submittedTransports[i]=postedTransports;submittedLoops[i]=loops;
    if(active.isObject()&&(appliedTransport[i]!=loadStamp(active)||repair)){
        appliedTransport[i]=loadStamp(active);const double speed=active["rate"];const bool playing=active["playing"];double raw=active["pos"];if(playing)raw+=std::max(0.,session-static_cast<double>(active["at"]))*1e-3*speed;
        const auto at=std::max<int64>(0,nativeNow+static_cast<int64>((shared->clock.toLocal(active["at"])-local)*1e6));sharedServo[i].notBeforeHostNs=std::max(static_cast<double>(at),static_cast<double>(nativeNow));
        {ScopedValueSetter<bool> suppress(applyingShared,true);decks[i].jog.end(Time::getMillisecondCounterHiRes(),true);}decks[i].playbackRate=speed;const double visible=syzygy::foldLoopPosition(raw,speed,activeLoop);decks[i].applyTransportState(visible,playing);refreshSyncControls();decks[i].refreshMetadata();
        displayAnchors[i]={true,raw,playing?speed:0,nativeNow,engine.snapshot().positionReports};if(playing&&getTimerInterval()!=16)startTimerHz(60);if(deck==fx.source.getSelectedId()-1)sendFxGrid(visible);
    }
}
void Booth::releaseUnusedSharedAssets(){
    if(!sharedTrackMode())return;std::set<String> used;for(int i=0;i<4;++i){const auto key=assetKey(shared->timelines.load(i));if(!key.isEmpty())used.insert(key);}for(const auto& p:publications)if(decks[p.deck].generation==p.generation)used.insert(p.key);
    for(auto it=sharedAssets.begin();it!=sharedAssets.end();){if(used.contains(it->first)||(!it->second.registered&&!it->second.received&&!it->second.registrationFailed&&it->second.failure.isEmpty())){++it;continue;}if(it->second.cancel)it->second.cancel->store(true);shared->releaseTrack(it->first.substring(0,64),it->first.substring(65));requestedAssets.erase(it->first);it=sharedAssets.erase(it);}
    for(auto it=requestedAssets.begin();it!=requestedAssets.end();){if(used.contains(it->first)){++it;continue;}shared->releaseTrack(it->first.substring(0,64),it->first.substring(65));it=requestedAssets.erase(it);}
}

void Booth::applySharedCues(size_t i){
    if(!sharedTrackMode()||i>=4||!decks[i].track||localPreparing[i])return;
    const auto load=shared->timelines.load(static_cast<int>(i));if(desiredLoad[i]!=loadStamp(load)||installedAsset[i]!=assetKey(load))return;
    const auto stamp=loadStamp(load);const auto revision=shared->cues.revision(static_cast<int>(i));if(cueProjection[i]==stamp&&cueRevision[i]==revision)return;
    cueProjection[i]=stamp;cueRevision[i]=revision;Array<var> facts;for(int slot=0;slot<8;++slot)facts.add(shared->cues.winner(load,slot));
    decks[i].applyHotBank(decks[i].track->hotCues);
    const auto point=shared->cues.winner(load,-1);const auto origin=decks[i].track->grid.origin;
    decks[i].applyCuePoint(point.isObject()?static_cast<double>(point["cue"]["timeSec"]):(origin>=0&&origin<decks[i].track->duration?origin:0.));
    for(size_t slot=0;slot<8;++slot)if(facts[static_cast<int>(slot)].isObject())decks[i].applyHotSlot(slot,facts[static_cast<int>(slot)]["cue"]);
}
