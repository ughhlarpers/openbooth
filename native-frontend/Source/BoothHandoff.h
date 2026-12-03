#pragma once
namespace {
File handoffFile(const String& identity){
    const auto home=SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME","");
    return (home.isEmpty()?File::getSpecialLocation(File::userApplicationDataDirectory):File(home))
        .getChildFile("SyzygyNativePreview/handoff-v1").getChildFile(identity+".json");
}
String sectionTime(int64 sample,int rate){return String(static_cast<double>(sample)/rate,6);}
String armedOrReadyLabel(bool owns,bool ready,bool armed,bool clockGood){
    if(armed)return owns?"Your deck · armed":"Other DJ · armed";
    if(ready)return String(owns?"Your deck · ready":"Other DJ · ready")+(clockGood?"":" · manual timing");
    return owns?"Your deck · select an entry cue and mark Ready":"Waiting for the deck owner";
}
}

void Booth::loadHandoffMetadata(int index){
    auto& local=handoffLocal[static_cast<size_t>(index)];
    const auto& track=decks[static_cast<size_t>(index)].track;
    if(!track||!syzygy::handoffId(track->identity,64)||track->frames<=0||!std::isfinite(track->sampleRate)
       ||track->sampleRate<8000||track->sampleRate>384000){local={};return;}
    if(local.track&&local.track->identity==track->identity&&local.track->frames==track->frames
       &&local.track->rate==track->sampleRate)return;
    local={};
    local.track=syzygy::HandoffTrack{track->identity,track->frames,static_cast<int>(track->sampleRate),track->prepared,{}};
    const auto file=handoffFile(track->identity);
    try {
        if(!file.existsAsFile())return;
        if(file.getSize()>syzygy::handoffFileLimit)throw std::runtime_error("Section file is oversized");
        const auto stored=syzygy::HandoffTrack::decode(syzygy::readJson(file));
        if(!stored||stored->identity!=track->identity||stored->frames!=track->frames||stored->rate!=track->sampleRate)
            throw std::runtime_error("Section file does not match the decoded track");
        local.track=*stored;
    }catch(const std::exception& e){
        if(handoffWindow)handoffWindow->panel->status.setText(String(e.what()),dontSendNotification);
    }
}
bool Booth::saveHandoffMetadata(int index,const syzygy::HandoffTrack& value){
    auto& statusLabel=handoffWindow->panel->status;
    try{
        if(!syzygy::HandoffTrack::decode(value.encode()))throw std::runtime_error("Sections must have valid, non-overlapping ranges");
        const auto file=handoffFile(value.identity);
        if(file.getParentDirectory().createDirectory().failed())throw std::runtime_error("Cannot open the handoff metadata directory");
        TemporaryFile replacement(file);
        syzygy::writeJson(replacement.getFile(),value.encode());
        if(!replacement.overwriteTargetFileWithTemporary())throw std::runtime_error("Cannot save the handoff metadata");
        for(auto& local:handoffLocal)if(local.track&&local.track->identity==value.identity&&
                                      local.track->rate==value.rate&&local.track->frames==value.frames){
            local.track=value;
            if(!value.find(local.entry)){local.entry.clear();local.ready=false;}
        }
        handoffLocal[static_cast<size_t>(index)].track=value;
        handoffLastPublish=0;
        return true;
    }catch(const std::exception& e){statusLabel.setText(String(e.what()),dontSendNotification);return false;}
}
bool Booth::handoffOwns(int deck)const{
    return !shared||!shared->active()||shared->ownsHandoffDeck(deck);
}
std::optional<syzygy::HandoffTrack> Booth::handoffMetadata(int index)const{
    const auto i=static_cast<size_t>(index);
    if(!decks[i].track)return {};
    if(handoffOwns(index))return handoffLocal[i].track;
    auto meta=syzygy::HandoffTrack::decode(shared->handoffState(index)["track"]);
    const auto& track=*decks[i].track;
    if(meta&&(meta->identity!=track.identity||meta->frames!=track.frames||meta->rate!=track.sampleRate))meta.reset();
    return meta;
}
bool Booth::handoffClockGood(){
    if(!syzygy::EngineFileHost::sourceOnly||!sharedTrackMode()||!shared->handoffNetworkFresh()||
       !audioReady||!engine.renderClockReady()||!shared->clock.settled()||
       shared->clock.pendingCorrectionMs()>3||shared->clock.jitter()>6||shared->clock.horizon()>100)return false;
    if(!shared->isAuthority()){
        const auto& samples=shared->clock.samples;
        if(samples.empty()||syzygy::SharedSession::localNow()-samples.back().at>2500)return false;
    }
    return true;
}
void Booth::fillHandoffEditor(bool resetSelection){
    auto& p=*handoffWindow->panel;
    const int deck=p.editor.getSelectedId()-1;
    if(deck<0)return;
    const auto& meta=handoffLocal[static_cast<size_t>(deck)].track;
    if(resetSelection){
        p.section.clear(dontSendNotification);
        if(meta)for(size_t i=0;i<meta->sections.size();++i)p.section.addItem(meta->sections[i].name(),static_cast<int>(i+1));
    }
    const auto chosen=p.section.getSelectedId()-1;
    if(meta&&chosen>=0&&static_cast<size_t>(chosen)<meta->sections.size()){
        const auto& section=meta->sections[static_cast<size_t>(chosen)];
        p.kind.setSelectedId(section.kind+1,dontSendNotification);p.custom.setText(section.label,false);
        p.start.setText(sectionTime(section.start,meta->rate),false);p.end.setText(sectionTime(section.end,meta->rate),false);
    }else{
        p.kind.setSelectedId(1,dontSendNotification);p.custom.clear();
        p.start.clear();p.end.clear();
    }
    p.trusted.setToggleState(meta&&meta->gridConfirmed,dontSendNotification);
}
void Booth::editHandoffSection(bool remove){
    auto& p=*handoffWindow->panel;
    const int index=p.editor.getSelectedId()-1;
    if(index<0||!handoffOwns(index))return;
    const auto& stored=handoffLocal[static_cast<size_t>(index)].track;
    if(!stored)return;
    auto next=*stored;
    const auto choice=p.section.getSelectedId()-1;
    const auto updating=choice>=0&&static_cast<size_t>(choice)<next.sections.size();
    if(remove&&!updating)return;
    String id=updating?next.sections[static_cast<size_t>(choice)].id:Uuid().toString().removeCharacters("-");
    if(updating)next.sections.erase(next.sections.begin()+choice);
    if(!remove){
        const auto parse=[&](const String& input)->std::optional<int64>{
            const auto text=input.trim();
            if(text.isEmpty()||!text.containsOnly("0123456789.")||text.retainCharacters(".").length()>1||
               text.removeCharacters(".").isEmpty())return {};
            const auto seconds=text.getDoubleValue(),sample=seconds*next.rate;
            if(!std::isfinite(sample)||sample<0||sample>static_cast<double>(next.frames)+.5)return {};
            return static_cast<int64>(std::llround(sample));
        };
        const auto start=parse(p.start.getText()),end=parse(p.end.getText());
        if(!start||!end||*start>=*end){
            p.status.setText("Enter a start and end within the track, in seconds",dontSendNotification);return;
        }
        const int kind=p.kind.getSelectedId()-1;
        next.sections.push_back({id,kind==5?p.custom.getText().trim():String{},kind,*start,*end});
        std::sort(next.sections.begin(),next.sections.end(),[](const auto& a,const auto& b){return a.start<b.start;});
    }
    if(saveHandoffMetadata(index,next)){
        fillHandoffEditor(true);
        if(!remove)for(size_t i=0;i<next.sections.size();++i)if(next.sections[i].id==id)
            p.section.setSelectedId(static_cast<int>(i+1),dontSendNotification);
        fillHandoffEditor(false);
        p.status.setText(remove?"Section deleted":"Section saved",dontSendNotification);
    }
}
void Booth::showHandoff(){
    if(!handoffWindow){
        handoffWindow=std::make_unique<syzygy::HandoffWindow>();
        handoffWindow->setLookAndFeel(&skin);
        auto& p=*handoffWindow->panel;
        handoffWindow->closing=[this]{cancelHandoff("Panel closed");if(!handoffArmed)handoffTimer.stopTimer();};
        p.editor.onChange=[this]{fillHandoffEditor(true);};
        p.incoming.onChange=[this]{handoffEntryKey.clear();handoffLastDisplay=0;tickHandoff();};
        p.outgoing.onChange=[this]{handoffLastDisplay=0;tickHandoff();};
        p.section.onChange=[this]{fillHandoffEditor(false);};
        p.fresh.onClick=[this,&p]{p.section.setSelectedId(0,dontSendNotification);fillHandoffEditor(false);};
        p.save.onClick=[this]{editHandoffSection(false);};
        p.remove.onClick=[this]{editHandoffSection(true);};
        const auto atPlayhead=[this,&p](TextEditor& target){
            const int i=p.editor.getSelectedId()-1;
            if(i>=0&&decks[static_cast<size_t>(i)].track)
                target.setText(String(std::max(0.,decks[static_cast<size_t>(i)].currentPosition()),6),false);
        };
        p.useStart.onClick=[&p,atPlayhead]{atPlayhead(p.start);};
        p.useEnd.onClick=[&p,atPlayhead]{atPlayhead(p.end);};
        p.trusted.onClick=[this,&p]{
            const int i=p.editor.getSelectedId()-1;
            if(i<0||!handoffOwns(i))return;
            if(auto next=handoffLocal[static_cast<size_t>(i)].track){
                next->gridConfirmed=p.trusted.getToggleState();saveHandoffMetadata(i,*next);
            }
        };
        p.entry.onChange=[this,&p]{
            const int i=p.incoming.getSelectedId()-1,selected=p.entry.getSelectedId()-1;
            if(i<0||!handoffOwns(i))return;
            auto& local=handoffLocal[static_cast<size_t>(i)];
            if(local.track&&selected>=0&&static_cast<size_t>(selected)<local.track->sections.size())
                local.entry=local.track->sections[static_cast<size_t>(selected)].id;
            else local.entry.clear();
            local.ready=false;handoffLastPublish=0;
        };
        p.ready.onClick=[this,&p]{
            const int i=p.incoming.getSelectedId()-1;
            if(i<0||!handoffOwns(i))return;
            auto& local=handoffLocal[static_cast<size_t>(i)];
            const auto selected=p.entry.getSelectedId()-1;
            if(local.track&&selected>=0&&static_cast<size_t>(selected)<local.track->sections.size())
                local.entry=local.track->sections[static_cast<size_t>(selected)].id;
            local.ready=p.ready.getToggleState()&&local.track&&local.track->find(local.entry)&&
                !engine.snapshot().decks[static_cast<size_t>(i)].playing;
            handoffLastPublish=0;
        };
        p.prepare.onClick=[this]{prepareHandoffCue();};
        p.arm.onClick=[this]{armHandoff();};
        p.cancel.onClick=[this]{cancelHandoff("Cancelled by DJ");};
    }
    handoffWindow->setVisible(true);handoffWindow->toFront(true);
    for(int i=0;i<4;++i)loadHandoffMetadata(i);
    fillHandoffEditor(true);
    handoffLastDisplay=0;handoffLastPublish=0;
    handoffTimer.startTimer(25);tickHandoff();
}
void Booth::prepareHandoffCue(){
    auto& p=*handoffWindow->panel;
    const int index=p.incoming.getSelectedId()-1;
    if(index<0||!handoffOwns(index)||handoffArmed)return;
    const auto i=static_cast<size_t>(index);
    const auto& local=handoffLocal[i];
    const auto* cue=local.track?local.track->find(local.entry):nullptr;
    auto& deck=decks[i];
    if(!cue||!deck.track||deck.playing||deck.cueHeld||deck.queuedStart||deck.startupPending||
       engine.snapshot().decks[i].playing)return;
    const double position=static_cast<double>(cue->start)/local.track->rate;
    if(shared&&shared->active()){
        if(!shared->clock.synced()||!deck.engineReady||!deck.transport(position,false,true))return;
    }else if(audioReady&&deck.engineReady){
        if(!deck.transport(position,false,true))return;
    }else deck.setPosition(position);
    p.status.setText("Entry cue prepared · deck stays paused",dontSendNotification);
}
std::optional<Booth::HandoffArm> Booth::handoffPlan(){
    if(!handoffWindow||!handoffClockGood())return {};
    const auto& p=*handoffWindow->panel;
    const int from=p.outgoing.getSelectedId()-1,to=p.incoming.getSelectedId()-1;
    if(from<0||to<0||from==to||!shared->ownsHandoffDeck(to))return {};
    const auto source=static_cast<size_t>(from),target=static_cast<size_t>(to);
    const auto& a=decks[source];
    const auto& b=decks[target];
    const auto outgoing=handoffMetadata(from);
    const auto& local=handoffLocal[target];
    const auto* cue=local.track?local.track->find(local.entry):nullptr;
    if(!outgoing||!outgoing->gridConfirmed||!local.track||!local.track->gridConfirmed||!local.ready||!cue||
       !a.track||!b.track||!a.engineReady||!b.engineReady||localPreparing[source]||localPreparing[target]||
       a.wave.loopActive||b.wave.loopActive||a.cueHeld||b.cueHeld||
       a.jog.active()||b.jog.active()||sharedJogBusy(source)||sharedJogBusy(target)||
       b.playing||b.queuedStart||b.startupPending)return {};
    const auto aLoad=shared->timelines.load(from),bLoad=shared->timelines.load(to);
    if(installedAsset[source]!=assetKey(aLoad)||installedAsset[target]!=assetKey(bLoad))return {};
    const auto now=shared->now();
    const auto aTransport=shared->timelines.transportAt(from,now),bTransport=shared->timelines.transportAt(to,now);
    if(!aTransport.isObject()||!bTransport.isObject()||!static_cast<bool>(aTransport["playing"])||
       static_cast<bool>(bTransport["playing"])||!shared->timelines.pendingRetirements(to,now).isEmpty()||
       !shared->timelines.pendingRetirements(from,now).isEmpty())return {};
    const auto snapshot=engine.snapshot();
    if(!snapshot.decks[source].playing||snapshot.decks[target].playing)return {};
    const auto& sample=snapshot.servoLatest[source];
    const auto nativeNow=engine.nowNs();
    const double age=(nativeNow-sample.renderHostNs)*1e-6;
    const double sourceRate=aTransport["rate"],targetRate=bTransport["rate"];
    if(!sample.correlated||sample.trackId!=engine.expectedTrackId(from)||sample.jogging||
       !std::isfinite(age)||age< -25||age>150||sourceRate<=0||targetRate<=0)return {};
    const auto position=sample.rawPosition+std::max(0.,age)*.001*sourceRate;
    const auto* section=outgoing->surrounding(position*outgoing->rate).second;
    if(!section)return {};
    const auto boundary=syzygy::handoffDownbeat(a.grid.value,section->start,outgoing->rate);
    const auto entry=syzygy::handoffDownbeat(b.grid.value,cue->start,local.track->rate);
    if(!boundary||!entry||*boundary>=a.track->duration||*entry>=b.track->duration)return {};
    const double due=now+(sample.renderHostNs-nativeNow)*1e-6+(*boundary-sample.rawPosition)*1000/sourceRate;
    if(due<=now||due-now>90000)return {};
    return HandoffArm{from,to,loadStamp(aLoad),loadStamp(bLoad),loadStamp(aTransport),loadStamp(bTransport),
        section->id,cue->id,*boundary,*entry,targetRate,due,snapshot.decks[target].pos,b.generation};
}
void Booth::armHandoff(){
    if(handoffArmed)return;
    const auto plan=handoffPlan();
    auto& ui=*handoffWindow->panel;
    if(!plan||plan->due-shared->now()<350){
        ui.status.setText("Manual handoff · arm earlier with a ready paused deck and confirmed downbeats",dontSendNotification);
        return;
    }
    handoffArmed=plan;
    handoffOutcome=syzygy::object({{"state","armed"},{"deck",plan->incoming},{"due",plan->due},{"cue",plan->cue}});
    handoffLastPublish=0;
    ui.status.setText("Armed · Play will start at the next section",dontSendNotification);
}
void Booth::cancelHandoff(const String& reason){
    if(!handoffArmed)return;
    const auto armed=*handoffArmed;
    if(armed.submitted){
        if(engine.nowNs()>=armed.nativeDue-3000000){
            if(handoffWindow)handoffWindow->panel->status.setText("Start is due · use the deck transport",dontSendNotification);
            return;
        }
        if(!shared||!shared->active()){
            const auto snapshot=engine.snapshot();
            if(audioReady&&decks[static_cast<size_t>(armed.incoming)].generation==armed.incomingGeneration&&
               !snapshot.decks[static_cast<size_t>(armed.incoming)].playing)
                engine.command(syzygy::object({{"t","transport"},{"deck",armed.incoming},{"playing",false},
                    {"pos",armed.pausedAt},{"rate",armed.rate},{"immediate",true},{"at_ns",engine.nowNs()}}));
        }else{
            const auto pending=shared->timelines.pendingRetirements(armed.incoming,shared->now());
            if(pending.size()==1&&pending[0]["peer"].toString()==shared->peerId()
               &&static_cast<int64>(pending[0]["through"])==armed.submitted&&
               loadStamp(shared->timelines.load(armed.incoming))==armed.incomingLoad){
                const auto retired=shared->cancelQueued(armed.incoming,armed.pausedAt,armed.rate,false,false);
                if(retired!=true){
                    if(handoffWindow)handoffWindow->panel->status.setText("Too late to cancel the scheduled start",dontSendNotification);
                    return;
                }
            }
        }
    }
    handoffArmed.reset();handoffLastPublish=0;
    handoffOutcome=syzygy::object({{"state","cancelled"},{"reason",reason}});
    if(handoffWindow)handoffWindow->panel->status.setText(reason,dontSendNotification);
}
void Booth::tickHandoff(){
    if(!handoffWindow)return;
    auto& ui=*handoffWindow->panel;
    const auto localNow=syzygy::SharedSession::localNow();
    for(int i=0;i<4;++i)loadHandoffMetadata(i);
    if(handoffArmed){
        const auto armed=*handoffArmed;
        if(armed.submitted){
            const auto snapshot=engine.snapshot();
            const auto incoming=static_cast<size_t>(armed.incoming);
            const auto& sample=snapshot.servoLatest[incoming];
            const auto& placement=sample.sourcePlacement;
            const auto current=shared?shared->timelines.transportAt(armed.incoming,shared->now()):var{};
            if(snapshot.decks[incoming].playing&&placement.applied&&placement.target==armed.cue&&
               static_cast<int64>(current["seq"])==armed.submitted&&shared&&current["peer"].toString()==shared->peerId()){
                const auto landing=engine.nowNs();
                const double estimated=sample.renderHostNs+(armed.cue-sample.rawPosition)*1e9/armed.rate;
                handoffOutcome=syzygy::object({{"state","played"},{"deck",armed.incoming},{"cue",armed.cue},
                    {"due",armed.due},{"nativeDue",armed.nativeDue},{"observed",landing},
                    {"requestedFrame",static_cast<int64>(placement.requested)},{"appliedFrame",static_cast<int64>(placement.applied)},
                    {"nativeBoundaryErrorMs",(estimated-armed.nativeDue)*1e-6}});
                handoffArmed.reset();handoffLastPublish=0;handoffLocal[incoming].ready=false;
                ui.status.setText("Handoff started",dontSendNotification);
            }else if(engine.nowNs()>armed.nativeDue+800000000){
                handoffArmed.reset();handoffLastPublish=0;
                handoffOutcome=syzygy::object({{"state","manual"},{"reason","No scheduled start was confirmed"}});
                ui.status.setText("Manual · no scheduled start was confirmed",dontSendNotification);
            }else if(!handoffClockGood()){
                cancelHandoff("Timing lost · check the deck before re-arming");
            }
        }else if(const auto current=handoffPlan();!current||armed.outgoing!=current->outgoing||
                 armed.incoming!=current->incoming||armed.outgoingLoad!=current->outgoingLoad||
                 armed.incomingLoad!=current->incomingLoad||armed.outgoingTransport!=current->outgoingTransport||
                 armed.incomingTransport!=current->incomingTransport||armed.next!=current->next||
                 armed.entry!=current->entry||std::abs(armed.boundary-current->boundary)>.002||
                 std::abs(armed.cue-current->cue)>.002||armed.rate!=current->rate||
                 std::abs(armed.due-current->due)>35){
            cancelHandoff("Handoff changed · re-arm when ready");
        }else{
            const auto now=shared->now();
            const auto remaining=current->due-now;
            const auto lead=shared->clock.horizon();
            if(remaining<lead+12){
                cancelHandoff("Boundary is too close · take over manually");
            }else if(remaining<=std::max(85.,lead*2+30)){
                const auto seq=shared->nextAuthorSequence();
                const auto nativeAt=engine.nowNs()+static_cast<int64>((current->due-now)*1e6);
                if(shared->transport(armed.incoming,armed.cue,armed.rate,true,true,false,false,current->due)){
                    handoffArmed->submitted=seq;handoffArmed->due=current->due;handoffArmed->nativeDue=nativeAt;
                    ui.status.setText("Start scheduled on the audio clock",dontSendNotification);
                }else cancelHandoff("Could not schedule · take over manually");
            }
        }
    }
    if(!handoffWindow->isVisible()){
        if(!handoffArmed)handoffTimer.stopTimer();
        return;
    }
    if(shared&&shared->active()&&localNow-handoffLastPublish>=1000){
        for(int i=0;i<4;++i){
            const auto& local=handoffLocal[static_cast<size_t>(i)];
            if(!local.track||!shared->ownsHandoffDeck(i))continue;
            const auto& grid=decks[static_cast<size_t>(i)].grid.value;
            const auto bpm=std::isfinite(grid.bpm)?jlimit(0.,500.,grid.bpm):0.;
            const auto downbeat=std::isfinite(grid.origin)?static_cast<int64>(
                std::llround(jlimit(-static_cast<double>(local.track->frames),static_cast<double>(local.track->frames),
                                    grid.origin*local.track->rate))):0;
            shared->publishHandoff(i,local.track->encode(),local.entry.isEmpty()?var{}:var(local.entry),
                                   local.ready,handoffArmed&&handoffArmed->incoming==i,bpm,downbeat);
        }
        handoffLastPublish=localNow;
    }
    if(localNow-handoffLastDisplay<125)return;
    handoffLastDisplay=localNow;
    const int from=ui.outgoing.getSelectedId()-1,to=ui.incoming.getSelectedId()-1,edit=ui.editor.getSelectedId()-1;
    if(from<0||to<0||edit<0)return;
    const auto& editor=handoffLocal[static_cast<size_t>(edit)].track;
    const auto editorKey=String(edit)+(editor?editor->identity:String{});
    if(handoffEditorKey!=editorKey){handoffEditorKey=editorKey;fillHandoffEditor(true);}
    const bool canEdit=editor&&handoffOwns(edit);
    for(auto* c:std::initializer_list<Component*>{&ui.section,&ui.kind,&ui.custom,&ui.start,&ui.end,&ui.useStart,
            &ui.useEnd,&ui.trusted,&ui.save,&ui.fresh,&ui.remove})c->setEnabled(canEdit);
    const auto source=handoffMetadata(from);
    const double position=decks[static_cast<size_t>(from)].currentPosition();
    auto reference=String("Manual · no live section markers");
    if(source){
        const auto [current,next]=source->surrounding(position*source->rate);
        reference="Current: "+(current?current->name():String("—"))+"    Next: "+(next?next->name():String("—"));
        if(next){
            const auto& grid=decks[static_cast<size_t>(from)].grid.value;
            const auto now=syzygy::handoffBeat(grid,position),boundary=syzygy::handoffBeat(grid,static_cast<double>(next->start)/source->rate);
            if(source->gridConfirmed&&now&&boundary&&*boundary>=*now)
                reference+="    "+String((*boundary-*now)/4,2)+" bars to go";
            else reference+="    Manual · check grid";
        }
    }
    ui.reference.setText(reference,dontSendNotification);
    const auto target=static_cast<size_t>(to);
    auto& selection=handoffLocal[target];
    const auto incoming=handoffMetadata(to);
    const bool owns=handoffOwns(to);
    String cueKey=String(to)+(owns?":local":":remote");
    if(incoming)for(const auto& section:incoming->sections)cueKey+=":"+section.id+section.name();
    const auto advertised=shared?shared->handoffState(to):var{};
    const auto entry=owns?selection.entry:advertised["entry"].toString();
    if(cueKey!=handoffEntryKey){
        handoffEntryKey=cueKey;ui.entry.clear(dontSendNotification);
        if(incoming)for(size_t i=0;i<incoming->sections.size();++i)
            ui.entry.addItem(incoming->sections[i].name(),static_cast<int>(i+1));
    }
    const auto* selected=incoming?incoming->find(entry):nullptr;
    ui.entry.setSelectedId(selected?static_cast<int>(selected-incoming->sections.data())+1:0,dontSendNotification);
    const bool ready=owns?selection.ready:static_cast<bool>(advertised["ready"]);
    ui.entry.setEnabled(owns&&incoming.has_value()&&!handoffArmed);
    ui.ready.setEnabled(owns&&selected&&!handoffArmed);
    ui.ready.setToggleState(ready,dontSendNotification);
    ui.prepare.setEnabled(owns&&selected&&!decks[target].playing&&!decks[target].queuedStart&&!handoffArmed);
    const auto plan=handoffArmed?std::optional<HandoffArm>{}:handoffPlan();
    ui.arm.setEnabled(plan&&plan->due-shared->now()>=350);
    ui.cancel.setEnabled(handoffArmed.has_value());
    const auto incomingLabel=!owns&&!incoming?"Manual · remote deck state unavailable":
        armedOrReadyLabel(owns,ready,static_cast<bool>(advertised["armed"])||(handoffArmed&&handoffArmed->incoming==to),
                          handoffClockGood());
    ui.incomingStatus.setText(incomingLabel,dontSendNotification);
}
var Booth::handoffReport()const{
    if(!handoffWindow)return {};
    const auto& p=*handoffWindow->panel;
    return syzygy::object({{"visible",handoffWindow->isVisible()},{"reference",p.reference.getText()},
        {"incoming",p.incomingStatus.getText()},{"status",p.status.getText()},{"outcome",handoffOutcome},
        {"armEnabled",p.arm.isEnabled()},{"armed",handoffArmed.has_value()},{"ready",p.ready.getToggleState()},
        {"incomingDeck",p.incoming.getSelectedId()},{"outgoingDeck",p.outgoing.getSelectedId()},
        {"entryItems",p.entry.getNumItems()},{"entry",p.entry.getSelectedId()}});
}
