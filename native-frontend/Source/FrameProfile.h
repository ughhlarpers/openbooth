#pragma once
// Acceptance-only workload: normal Solo controls and real muted native audio.
// No protocol trace, Room, recording writer or per-frame JSON serialization.
class FrameProfile final : private Timer {
    Booth& booth;File output;std::function<void(bool)> finished;
    syzygy::ProcessSampler processes;
    syzygy::WavePaintStats mainPaints,overviewPaints;
    syzygy::RecentNumbers callbacks;
    Array<var> stages,resourceSamples;
    double began=Time::getMillisecondCounterHiRes(),stageAt=0,lastTick=0,lastResourceSample=0;
    int stage=-1;bool measuring=false,capturing=false;
    const std::array<const char*,4> modes{"all-waves","without-overviews","controls-only","restored-waves"};
    String renderer;bool pathPainter=false;
    bool foreground()const{
#if JUCE_WINDOWS
        DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);return pid==GetCurrentProcessId();
#else
        return Process::isForegroundProcess();
#endif
    }
    void instrument(bool on){mainPaints.reset(on);overviewPaints.reset(on);for(size_t i=0;i<4;++i){auto& d=booth.decks[i];if(on){d.wave.frameObserved=[this,i](double start,double end){mainPaints.painted(i,start,end);};d.overview.frameObserved=[this,i](double start,double end){overviewPaints.painted(i,start,end);};}else{d.wave.frameObserved=nullptr;d.overview.frameObserved=nullptr;}}}
    void fail(const String& message){stopTimer();instrument(false);processes.setActive(false);booth.stopAudio();syzygy::writeJson(output,syzygy::object({{"status","FAIL"},{"message",message},{"stages",stages}}));finished(false);}
    void changeStage(double now){
        ++stage;if(stage>=static_cast<int>(modes.size())){complete();return;}
        measuring=capturing=false;stageAt=now;callbacks.clear();resourceSamples.clear();lastResourceSample=0;
        const bool mains=stage!=2,overviews=stage==0||stage==3;
        for(auto& d:booth.decks){d.wave.setVisible(mains);d.overview.setVisible(overviews);}instrument(true);
    }
    void complete(){
        stopTimer();instrument(false);processes.setActive(false);
        {FileOutputStream image(output.withFileExtension("png"));PNGImageFormat().writeImageToStream(booth.createComponentSnapshot(booth.getLocalBounds()),image);}
        booth.stopAudio();bool pass=stages.size()==4;
        for(const auto& s:stages)pass&=static_cast<bool>(s["programme"]["finite"])&&static_cast<double>(s["programme"]["acRms"])>.0001&&static_cast<double>(s["mainsPeak"])==0;
        syzygy::writeJson(output,syzygy::object({{"status",pass?"PASS":"FAIL"},{"renderer",renderer},{"pathPainter",pathPainter},{"stages",stages},{"scope","One real native Solo app, four synthetic seven-minute tracks, muted mains and nonzero programme taps. On-demand counters, no verbose acceptance writer. Paint callbacks are not GPU-presented FPS; no hardware listening or WAN acceptance."}}));finished(pass);
    }
    void timerCallback()override{
        const auto now=Time::getMillisecondCounterHiRes();const auto state=booth.engine.snapshot();
        if(state.error.isNotEmpty()){fail(state.error);return;}
        if(stage<0){if(now-began>20000){fail("Audio/track buffering timeout");return;}if(!booth.audioReady||!std::all_of(booth.decks.begin(),booth.decks.end(),[](const Deck& d){return d.engineReady;}))return;for(auto& d:booth.decks)d.play.onClick();processes.setActive(true);changeStage(now);return;}
        const double elapsed=now-stageAt;
        if(!measuring&&elapsed>=2000){instrument(true);callbacks.clear();lastTick=0;measuring=true;}
        if(measuring){if(lastTick>0)callbacks.add(now-lastTick);lastTick=now;for(size_t i=0;i<4;++i){mainPaints.mode(i,booth.decks[i].playing,booth.decks[i].wave.isShowing(),now);overviewPaints.mode(i,booth.decks[i].playing,booth.decks[i].overview.isShowing(),now);}
            const auto r=processes.report();const double at=r["capturedMonotonicMs"];if(at>lastResourceSample){resourceSamples.add(r);lastResourceSample=at;}}
        if(!capturing&&elapsed>=6500){capturing=true;booth.engine.beginProgrammeCapture();}
        if(elapsed<7200)return;
        const auto pcm=booth.engine.programmeCapture();double sum=0,energy=0;bool finite=true;for(const auto x:pcm){sum+=x;energy+=x*x;finite&=std::isfinite(x);}const auto mean=pcm.empty()?0:sum/pcm.size();
        stages.add(syzygy::object({{"mode",modes[static_cast<size_t>(stage)]},{"foregroundAtCheckpoint",foreground()},{"secondsMeasured",(elapsed-2000)/1000},{"mainWaveforms",mainPaints.report(now)},{"overviews",overviewPaints.report(now)},{"callbackIntervalMs",callbacks.report()},{"resources",resourceSamples},{"mainsPeak",state.mainsPeak},{"programme",syzygy::object({{"samples",static_cast<int>(pcm.size())},{"finite",finite},{"acRms",pcm.empty()?0:std::sqrt(std::max(0.,energy/pcm.size()-mean*mean))}})}}));changeStage(now);
    }
public:
    FrameProfile(Booth& b,const File& configFile,File out,std::function<void(bool)> done):booth(b),output(std::move(out)),finished(std::move(done)){
        const auto config=syzygy::readJson(configFile);pathPainter=static_cast<bool>(config["pathPainter"]);output.getParentDirectory().createDirectory();
        if(auto* peer=booth.getPeer()){const auto names=peer->getAvailableRenderingEngines();if(syzygy::eventNumber(config["renderer"])){const int index=config["renderer"];if(index<0||index>=names.size())throw std::runtime_error("Unsupported renderer index");peer->setCurrentRenderingEngine(index);}renderer=names[peer->getCurrentRenderingEngine()];}
        auto t=std::make_shared<Track>();t->sampleRate=24000;t->channels=2;t->duration=420;t->frames=static_cast<int>(t->duration*t->sampleRate);t->grid={120,0,{},false};t->bpm=120;t->title="Frame workload";t->identity=String::repeatedString("a",64);t->pcm=booth.tempRoot.getChildFile("frame-workload.f32");
        {FileOutputStream pcm(t->pcm);std::array<float,8192> block{};for(int c=0;c<2;++c)for(int start=0;start<t->frames;start+=static_cast<int>(block.size())){const auto count=static_cast<int>(jmin<int64>(static_cast<int64>(block.size()),t->frames-start));for(int i=0;i<count;++i)block[static_cast<size_t>(i)]=static_cast<float>(.04*std::sin((start+i)*2*MathConstants<double>::pi*(c?330:220)/t->sampleRate));if(!pcm.write(block.data(),static_cast<size_t>(count)*sizeof(float)))throw std::runtime_error("Cannot write frame fixture");}}
        t->bands.resize(static_cast<size_t>(t->duration*150*3));for(size_t i=0;i<t->bands.size()/3;++i){const auto pulse=std::exp(-static_cast<double>(i%75)/12);t->bands[i*3]=static_cast<unsigned char>(18+90*pulse);t->bands[i*3+1]=static_cast<unsigned char>(10+55*pulse);t->bands[i*3+2]=static_cast<unsigned char>(5+35*pulse);}
        for(size_t i=0;i<4;++i){booth.decks[i].show(t);booth.decks[i].wave.rasterEnabled=booth.decks[i].overview.rasterEnabled=!pathPainter;}booth.startMutedCheck();booth.getTopLevelComponent()->toFront(true);startTimer(20);
    }
    ~FrameProfile()override{stopTimer();instrument(false);}
};
