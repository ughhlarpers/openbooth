#pragma once
namespace {
File waveformPreferencesFile(){return syzygy::audioPreferencesFile().getSiblingFile("waveform-display-v1.json");}
var performanceOutputTiming(const var& configuration,double sampleRate){
    const auto duration=[sampleRate](const var& frames)->var{
        if(!std::isfinite(sampleRate)||sampleRate<=0||!syzygy::eventNumber(frames)
            ||static_cast<double>(frames)<=0)return {};
        return static_cast<double>(frames)*1000/sampleRate;
    };
    const auto latency=configuration["latency_ms"];
    return syzygy::object({
        {"backend",configuration["backend"]},
        {"bufferFrames",configuration["buffer_frames"]},
        {"bufferDurationMs",duration(configuration["buffer_frames"])},
        {"periodFrames",configuration["period_frames"]},
        {"queueFrames",configuration["queue_frames"]},
        {"queueDurationMs",duration(configuration["queue_frames"])},
        {"deviceReportedLatencyMs",syzygy::eventNumber(latency)&&static_cast<double>(latency)>0?latency:var{}},
        {"endToEndLatencyMs",var{}},
        {"latencyScope","Configured buffers and driver-reported latency describe the selected output. End-to-end latency has not been measured."}
    });
}
}
void Booth::restoreWaveformPreferences(){
    const auto file=waveformPreferencesFile();
    try{
        if(file.existsAsFile()&&file.getSize()<8192){
            const auto value=syzygy::readJson(file)["reducedMovingDetail"];
            setReducedMotionWaveforms(value.isBool()&&static_cast<bool>(value));
        }
    }catch(const std::exception&){}
}
void Booth::setReducedMotionWaveforms(bool enabled){
    reduceMovingWaveformDetail=enabled;
    for(auto& deck:decks)deck.wave.setReducedMotionDetail(enabled);
}
juce::var Booth::performanceReport(){
    const auto a=engine.snapshot();
    Array<var> deckStates;for(const auto& d:decks)deckStates.add(syzygy::object({{"loaded",d.track!=nullptr},{"ready",d.engineReady},{"playing",d.playing}}));
    auto report=syzygy::object({{"schema",1},{"application","OpenBooth Native"},{"version",JUCEApplicationBase::getInstance()->getApplicationVersion()},{"capturedAt",Time::getCurrentTime().toISO8601(true)},{"os",SystemStats::getOperatingSystemName()},
        {"network",shared?shared->performanceStatus():syzygy::object({{"phase","offline"}})},
        {"audio",syzygy::object({{"running",engine.running()},{"ready",a.ready},{"device",a.device},{"sampleRate",a.rate},{"channels",a.channels},{"engineHealth",a.health.report()},{"positionReports",static_cast<int64>(a.positionReports)},{"servoDropped",static_cast<int64>(a.servoDropped)},{"anchorDropped",static_cast<int64>(a.anchorDropped)}})},
        {"waveforms",wavePaints.report(Time::getMillisecondCounterHiRes())},{"reducedMovingWaveformDetail",reduceMovingWaveformDetail},{"decks",deckStates},{"backgroundJobs",jobs.getNumJobs()},{"recording",recording},{"programmeOutput",engine.programmeOutput.report()}});
    auto* audio=report["audio"].getDynamicObject();
    const auto timing=performanceOutputTiming(a.deviceHello,a.rate);
    for(const auto& field:timing.getDynamicObject()->getProperties())audio->setProperty(field.name,field.value);
   #if defined(SYZYGY_SOURCE_ONLY)
    audio->setProperty("sourcePcmResidentBytes",engine.sourcePcmResidentBytes());
    audio->setProperty("sourcePcmBudgetBytes",static_cast<juce::int64>(engine.sourcePcmBudget()));
    audio->setProperty("sourceDiskMissedBlocks",engine.sourceDiskMissedBlocks());
    const auto preparing=engine.sourcePcmPreparingDeck();
    audio->setProperty("sourcePcmPreparingDeck",preparing<0?var{}:var(preparing+1));
   #endif
    return report;
}
void Booth::showPerformance(){
    if(!performanceWindow){performanceWindow=std::make_unique<syzygy::PerformanceWindow>(syzygy::EngineFileHost::sourceOnly?&render:nullptr);performanceWindow->setLookAndFeel(&skin);auto* panel=performanceWindow->panel;
        panel->reducedWaveforms.setToggleState(reduceMovingWaveformDetail,dontSendNotification);
        panel->reducedWaveforms.onClick=[this,panel]{
            const bool enabled=panel->reducedWaveforms.getToggleState();
            setReducedMotionWaveforms(enabled);
            saves.addJob(new Job([enabled,safe=Component::SafePointer<Booth>(this)]{
                try{
                    const auto file=waveformPreferencesFile();
                    if(file.getParentDirectory().createDirectory().failed())throw std::runtime_error("Cannot create the preferences folder");
                    TemporaryFile staged(file);
                    syzygy::writeJson(staged.getFile(),syzygy::object({{"reducedMovingDetail",enabled}}));
                    if(!staged.overwriteTargetFileWithTemporary())throw std::runtime_error("Cannot save waveform detail");
                }catch(const std::exception& e){
                    const String error=e.what();
                    MessageManager::callAsync([safe,error]{if(safe&&!safe->closing->load())safe->status.setText(error,dontSendNotification);});
                }
            }),true);
        };
        panel->state=[this]{return performanceReport();};panel->activeChanged=[this](bool active){wavePaints.reset(active);for(size_t i=0;i<4;++i){if(active)decks[i].wave.frameObserved=[this,i](double began,double ended){wavePaints.painted(i,began,ended);};else decks[i].wave.frameObserved=nullptr;}};
        panel->observe=[this](double now){const auto* peer=getPeer();const bool shown=isShowing()&&(!peer||!peer->isMinimised());for(size_t i=0;i<4;++i)wavePaints.mode(i,decks[i].playing||decks[i].jog.active()||(sharedTrackMode()&&sharedJogBusy(i)),shown&&decks[i].wave.isShowing(),now);};
    }themeWindow(*performanceWindow,skin);performanceWindow->setVisible(true);performanceWindow->toFront(true);performanceWindow->panel->begin();
}
