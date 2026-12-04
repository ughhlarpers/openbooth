#pragma once
#include <algorithm>
#include <cmath>
#include <numeric>
// Device-free actual-window waveform profile.
//
// Uses the real Booth, Deck and Waveform components, a real visible window and
// the real 60 Hz booth timer, but starts the engine through the existing
// live-stub.cjs simulation (`Booth::startSimulation`). It never calls
// `startMutedCheck` and never opens an audio or MIDI device.
//
// Eight stages: one/four moving decks x full waves, hidden overviews, hidden
// main waves, and controls only. Paint durations come from Waveform's
// frameObserved callback; callback gaps come from an independent 10 ms timer;
// CPU/private memory come from the existing ProcessSampler. Paint-callback
// rate is not presented FPS.
class WaveWindowProfile final : private Timer {
    Booth& booth;
    File output;
    std::function<void(bool)> finished;
    syzygy::ProcessSampler processes;
    syzygy::WavePaintStats mainPaints,overviewPaints;
    EventLoopProbe loopProbe;
    Array<var> stages,resources;
    std::array<uint64_t,4> mainPaintsSeen{},overviewPaintsSeen{},mainBuilds{},overviewBuilds{};
    double began=Time::getMillisecondCounterHiRes(),stageAt=0,measureAt=0,lastResourceSample=0;
    int stage=-1;
    bool measuring=false;
    bool mainRaster=true;
    bool fullViewsOnly=false;
    String renderer;
    struct StageDef{int decks;bool main;bool overview;const char* name;};
    static constexpr std::array<StageDef,8> defs{{
        {1,true,true,"one-full"},
        {1,true,false,"one-without-overviews"},
        {1,false,true,"one-without-waves"},
        {1,false,false,"one-controls-only"},
        {4,true,true,"four-full"},
        {4,true,false,"four-without-overviews"},
        {4,false,true,"four-without-waves"},
        {4,false,false,"four-controls-only"}}};

    static double valueOrZero(const var& value){return value.isVoid()?0.:static_cast<double>(value);}
    static var boundsOf(const Component& component){
        const auto bounds=component.getBounds();
        return syzygy::object({{"x",bounds.getX()},{"y",bounds.getY()},
            {"width",bounds.getWidth()},{"height",bounds.getHeight()}});
    }
    static var statsOf(const std::vector<double>& values){
        if(values.empty())return syzygy::object({{"samples",0}});
        const auto total=std::accumulate(values.begin(),values.end(),0.);
        return syzygy::object({{"samples",static_cast<int>(values.size())},
            {"mean",total/static_cast<double>(values.size())},
            {"maximum",*std::max_element(values.begin(),values.end())}});
    }
    static juce::int64 imageChecksum(const juce::Image& image){
        const juce::Image::BitmapData data(image,juce::Image::BitmapData::readOnly);
        const auto rowBytes=static_cast<size_t>(data.pixelStride)*static_cast<size_t>(data.width);
        juce::uint64 hash=1469598103934665603ULL;
        for(int y=0;y<data.height;++y){
            const auto* row=data.getLinePointer(y);
            for(size_t x=0;x<rowBytes;++x)hash=(hash^row[x])*1099511628211ULL;
        }
        return static_cast<juce::int64>(hash);
    }
    bool foreground()const{
#if JUCE_WINDOWS
        DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);return pid==GetCurrentProcessId();
#else
        return Process::isForegroundProcess();
#endif
    }
    double backingScale()const{return booth.getPeer()?booth.getPeer()->getPlatformScaleFactor():0.;}
    double displayScale()const{
        auto& displays=Desktop::getInstance().getDisplays();
        const auto* display=displays.getDisplayForRect(booth.getScreenBounds());
        if(display==nullptr)display=displays.getPrimaryDisplay();
        return display?display->scale:0.;
    }
    void setPlaying(size_t index,bool run){
        auto& deck=booth.decks[index];
        if(!deck.engineReady)return;
        if(run&&!deck.playing&&!deck.startupPending&&!deck.queuedStart)deck.play.onClick();
        else if(!run&&(deck.playing||deck.startupPending||deck.queuedStart))deck.play.onClick();
    }
    void instrument(bool on){
        for(size_t i=0;i<4;++i){
            auto& deck=booth.decks[i];
            if(on){
                deck.wave.frameObserved=[this,i](double start,double end){++mainPaintsSeen[i];mainPaints.painted(i,start,end);};
                deck.overview.frameObserved=[this,i](double start,double end){++overviewPaintsSeen[i];overviewPaints.painted(i,start,end);};
            }else{
                deck.wave.frameObserved=nullptr;
                deck.overview.frameObserved=nullptr;
            }
        }
    }
    void fail(const String& message){
        stopTimer();instrument(false);processes.setActive(false);booth.stopAudio();
        syzygy::writeJson(output,syzygy::object({{"status","FAIL"},{"message",message},
            {"audioDeviceOpened",false},{"simulation",true},{"stages",stages}}));
        finished(false);
    }
    var resourceSummary()const{
        std::vector<double> hostCpu,guiCpu,privateCommit,guiPrivate,workingSet;
        for(const auto& sample:resources){
            if(!sample.isObject())continue;
            if(!sample["privateCommittedBytes"].isVoid())privateCommit.push_back(valueOrZero(sample["privateCommittedBytes"]));
            if(auto* rows=sample["processes"].getArray())for(const auto& row:*rows){
                if(row["image"].toString()!="Syzygy Native Preview.exe")continue;
                if(!row["cpuPercentHostCapacity"].isVoid())guiCpu.push_back(valueOrZero(row["cpuPercentHostCapacity"]));
                if(!row["privateCommittedBytes"].isVoid())guiPrivate.push_back(valueOrZero(row["privateCommittedBytes"]));
                if(!row["workingSetBytes"].isVoid())workingSet.push_back(valueOrZero(row["workingSetBytes"]));
            }
            if(!sample["cpuPercentHostCapacity"].isVoid())hostCpu.push_back(valueOrZero(sample["cpuPercentHostCapacity"]));
        }
        return syzygy::object({{"scope","ProcessSampler 1 Hz samples; whole privateCommit includes the simulated engine child, gui fields are the GUI process only"},
            {"wholeProcessCpuMean",statsOf(hostCpu)},{"guiProcessCpuMean",statsOf(guiCpu)},
            {"wholeProcessPrivateCommit",statsOf(privateCommit)},{"guiProcessPrivateCommit",statsOf(guiPrivate)},
            {"guiProcessWorkingSet",statsOf(workingSet)}});
    }
    var viewBytes()const{
        juce::int64 bandSize=0,rgbSize=0,bandCapacity=0,rgbCapacity=0,raster=0;
        for(const auto& deck:booth.decks)for(const auto* view:{&deck.wave,&deck.overview}){
            bandSize+=static_cast<juce::int64>(view->bandBytes());
            rgbSize+=static_cast<juce::int64>(view->rgbBytes());
            bandCapacity+=static_cast<juce::int64>(view->bandCapacityBytes());
            rgbCapacity+=static_cast<juce::int64>(view->rgbCapacityBytes());
            raster+=static_cast<juce::int64>(view->rasterBytes());
        }
        return syzygy::object({{"bandBytes",bandSize},{"rgbBytes",rgbSize},
            {"bandCapacityBytes",bandCapacity},{"rgbCapacityBytes",rgbCapacity},
            {"rasterBytesNominal",raster},
            {"scope","Eight waveform views; rasterBytesNominal is width*height*4, not the software allocation size"}});
    }
    var stageReport(double now){
        const auto& def=defs[static_cast<size_t>(stage)];
        const auto main=mainPaints.report(now),overview=overviewPaints.report(now);
        Array<var> decks;
        for(size_t i=0;i<4;++i){
            const auto& deck=booth.decks[i];
            decks.add(syzygy::object({{"deck",static_cast<int>(i)},
                {"playing",deck.playing},{"engineReady",deck.engineReady},
                {"directWhileMoving",deck.wave.directWhileMoving},
                {"waveVisible",deck.wave.isVisible()},{"waveShowing",deck.wave.isShowing()},
                {"overviewVisible",deck.overview.isVisible()},{"overviewShowing",deck.overview.isShowing()},
                {"position",deck.wave.position},{"wave",boundsOf(deck.wave)},{"overview",boundsOf(deck.overview)},
                {"mainPaintCalls",static_cast<juce::int64>(mainPaintsSeen[i])},
                {"overviewPaintCalls",static_cast<juce::int64>(overviewPaintsSeen[i])},
                {"mainRasterRebuilds",static_cast<juce::int64>(deck.wave.rasterBuildCount()-mainBuilds[i])},
                {"overviewRasterRebuilds",static_cast<juce::int64>(deck.overview.rasterBuildCount()-overviewBuilds[i])}}));
        }
        return syzygy::object({{"name",def.name},{"deckCount",def.decks},
            {"mainVisible",def.main},{"overviewVisible",def.overview},
            {"foreground",foreground()},{"backingScale",backingScale()},{"displayScale",displayScale()},
            {"renderer",renderer},{"booth",boundsOf(booth)},
            {"mainWaveforms",main},{"overviews",overview},
            {"callbackGaps",loopProbe.report()},{"resources",resources},{"resourceSummary",resourceSummary()},
            {"viewBytes",viewBytes()},{"decks",decks}});
    }
    void changeStage(double now){
        do {++stage;} while(fullViewsOnly&&stage<static_cast<int>(defs.size())
                            &&(!defs[static_cast<size_t>(stage)].main||!defs[static_cast<size_t>(stage)].overview));
        if(stage>=static_cast<int>(defs.size())){complete();return;}
        const auto& def=defs[static_cast<size_t>(stage)];
        booth.singleDeck=def.decks==1;booth.focused=0;booth.resized();
        booth.getTopLevelComponent()->toFront(true);
        for(size_t i=0;i<4;++i){
            auto& deck=booth.decks[i];
            deck.wave.setVisible(def.main);
            deck.overview.setVisible(def.overview);
            setPlaying(i,def.decks==4||i==0);
        }
        for(size_t i=0;i<4;++i){
            mainPaintsSeen[i]=0;overviewPaintsSeen[i]=0;
            mainBuilds[i]=booth.decks[i].wave.rasterBuildCount();
            overviewBuilds[i]=booth.decks[i].overview.rasterBuildCount();
        }
        mainPaints.reset(true);overviewPaints.reset(true);
        for(size_t i=0;i<4;++i){
            mainPaints.mode(i,booth.decks[i].playing,booth.decks[i].wave.isShowing(),now);
            overviewPaints.mode(i,booth.decks[i].playing,booth.decks[i].overview.isShowing(),now);
        }
        loopProbe.gaps.clear();resources.clear();lastResourceSample=0;
        measuring=false;stageAt=now;measureAt=0;
        booth.repaint();
    }
    var staticGridCheck(){
        booth.singleDeck=true;booth.focused=0;booth.resized();
        for(size_t i=0;i<4;++i){
            setPlaying(i,false);
            booth.decks[i].wave.setVisible(i==0);
            booth.decks[i].overview.setVisible(i==0);
        }
        auto& deck=booth.decks[0];
        deck.wave.setMoving(false);
        deck.wave.position=deck.overview.position=30;
        const auto snapshot=[&]{return booth.createComponentSnapshot(booth.getLocalBounds(),true,1.f);};
        snapshot();const auto firstBuilds=deck.wave.rasterBuildCount();
        snapshot();const auto secondBuilds=deck.wave.rasterBuildCount();
        const auto before=imageChecksum(snapshot());const auto thirdBuilds=deck.wave.rasterBuildCount();
        deck.grid.value.origin+=.01;for(auto& beat:deck.grid.value.beats)beat+=.01;deck.grid.notify();
        const auto edited=imageChecksum(snapshot());const auto editBuilds=deck.wave.rasterBuildCount();
        const bool cached=secondBuilds==firstBuilds+1&&thirdBuilds==secondBuilds&&editBuilds==thirdBuilds;
        const bool changed=edited!=before;
        return syzygy::object({{"firstBuilds",static_cast<juce::int64>(firstBuilds)},
            {"secondBuilds",static_cast<juce::int64>(secondBuilds)},
            {"thirdBuilds",static_cast<juce::int64>(thirdBuilds)},
            {"editBuilds",static_cast<juce::int64>(editBuilds)},
            {"stationaryCacheReused",cached},{"gridEditChangedPixels",changed},{"pass",cached&&changed}});
    }
    void complete(){
        stopTimer();instrument(false);processes.setActive(false);
        const auto device=booth.engine.snapshot().device;
        const auto staticGrid=staticGridCheck();
        {FileOutputStream image(output.withFileExtension("png"));
         PNGImageFormat().writeImageToStream(booth.createComponentSnapshot(booth.getLocalBounds()),image);}
        booth.stopAudio();
        bool pass=stages.size()==(fullViewsOnly?2:static_cast<int>(defs.size()));
        for(const auto& stageRow:stages){
            const bool mainVisible=stageRow["mainVisible"];
            const bool overviewVisible=stageRow["overviewVisible"];
            const auto& decks=*stageRow["decks"].getArray();
            bool mainCalled=false,overviewCalled=false;
            for(const auto& deck:decks){
                mainCalled|=static_cast<juce::int64>(deck["mainPaintCalls"])>0;
                overviewCalled|=static_cast<juce::int64>(deck["overviewPaintCalls"])>0;
            }
            if(mainVisible)pass&=mainCalled;else pass&=!mainCalled;
            if(overviewVisible)pass&=overviewCalled;else pass&=!overviewCalled;
        }
        syzygy::writeJson(output,syzygy::object({{"status",pass?"PASS":"FAIL"},
            {"simulation",true},{"audioDeviceOpened",false},
            {"engineDevice",device},
            {"backingScale",backingScale()},{"displayScale",displayScale()},{"renderer",renderer},
            {"mainRaster",mainRaster},
            {"reducedMovingWaveformDetail",booth.reduceMovingWaveformDetail},
            {"stages",stages},{"staticGrid",staticGrid},
            {"scope","Actual visible native window and real 60 Hz booth timer with simulated engine IPC (live-stub.cjs). Paint callback durations and UI timer gaps; not presented FPS, GPU presentation, physical audio/MIDI, listening, WAN or macOS acceptance."}}));
        finished(pass);
    }
    void timerCallback()override{
        const auto now=Time::getMillisecondCounterHiRes();
        const auto state=booth.engine.snapshot();
        if(!state.error.isEmpty()){fail(state.error);return;}
        if(stage<0){
            if(now-began>40000){fail("Simulated engine or four tracks did not become ready");return;}
            if(!booth.audioReady||!std::all_of(booth.decks.begin(),booth.decks.end(),[](const Deck& deck){return deck.engineReady;}))return;
            processes.setActive(true);
            for(size_t i=0;i<4;++i)setPlaying(i,true);
            booth.getTopLevelComponent()->toFront(true);
            changeStage(now);return;
        }
        const auto elapsed=now-stageAt;
        if(!measuring&&elapsed>=1500){
            measuring=true;measureAt=now;
            mainPaints.reset(true);overviewPaints.reset(true);
            for(size_t i=0;i<4;++i){
                mainPaintsSeen[i]=0;overviewPaintsSeen[i]=0;
                mainBuilds[i]=booth.decks[i].wave.rasterBuildCount();
                overviewBuilds[i]=booth.decks[i].overview.rasterBuildCount();
                mainPaints.mode(i,booth.decks[i].playing,booth.decks[i].wave.isShowing(),now);
                overviewPaints.mode(i,booth.decks[i].playing,booth.decks[i].overview.isShowing(),now);
            }
            loopProbe.gaps.clear();resources.clear();lastResourceSample=0;
            return;
        }
        if(measuring){
            const auto report=processes.report();
            const auto at=report.isObject()?report["capturedMonotonicMs"]:var{};
            if(!at.isVoid()&&static_cast<double>(at)>lastResourceSample){resources.add(report);lastResourceSample=static_cast<double>(at);}
            for(size_t i=0;i<4;++i){
                mainPaints.mode(i,booth.decks[i].playing,booth.decks[i].wave.isShowing(),now);
                overviewPaints.mode(i,booth.decks[i].playing,booth.decks[i].overview.isShowing(),now);
            }
        }
        if(elapsed<6500)return;
        stages.add(stageReport(now));
        changeStage(now);
    }
public:
    WaveWindowProfile(Booth& boothToProfile,File destination,std::function<void(bool)> done)
        :booth(boothToProfile),output(std::move(destination)),finished(std::move(done)){
        const auto rasterSetting=SystemStats::getEnvironmentVariable("SYZYGY_WAVE_WINDOW_MAIN_RASTER","");
        fullViewsOnly=SystemStats::getEnvironmentVariable("SYZYGY_WAVE_WINDOW_FULL_VIEWS_ONLY","")=="1";
        const auto detailSetting=SystemStats::getEnvironmentVariable("SYZYGY_WAVE_WINDOW_REDUCE_MOTION","");
        if(detailSetting=="0"||detailSetting=="1"){
            booth.showPerformance();
            booth.performanceWindow->panel->reducedWaveforms.setToggleState(detailSetting=="1",sendNotificationSync);
            booth.performanceWindow->closeButtonPressed();
        }
        output.getParentDirectory().createDirectory();
        if(auto* peer=booth.getPeer()){
            const auto names=peer->getAvailableRenderingEngines();
            if(!names.isEmpty())renderer=names[peer->getCurrentRenderingEngine()];
        }
        auto track=std::make_shared<Track>();
        track->sampleRate=24000;track->channels=2;track->duration=180;
        track->frames=static_cast<int64>(track->duration*track->sampleRate);
        track->grid={120,0,{},false};track->bpm=120;
        track->title="Wave window workload";track->identity=String::repeatedString("w",64);
        track->pcm=booth.tempRoot.getChildFile("wave-window.f32");
        {FileOutputStream pcm(track->pcm);std::array<float,8192> block{};
         for(int channel=0;channel<2;++channel)for(int64 offset=0;offset<track->frames;offset+=static_cast<int64>(block.size())){
             const auto count=static_cast<int>(jmin<int64>(static_cast<int64>(block.size()),track->frames-offset));
             for(int i=0;i<count;++i)block[static_cast<size_t>(i)]=static_cast<float>(.04*std::sin((offset+i)*2*MathConstants<double>::pi*(channel?330:220)/track->sampleRate));
             if(!pcm.write(block.data(),static_cast<size_t>(count)*sizeof(float)))throw std::runtime_error("Cannot write wave window fixture");
         }}
        track->bands.resize(static_cast<size_t>(track->duration*150*3));
        for(size_t i=0;i<track->bands.size()/3;++i){
            const auto pulse=std::exp(-static_cast<double>(i%75)/12);
            track->bands[i*3]=static_cast<unsigned char>(18+90*pulse);
            track->bands[i*3+1]=static_cast<unsigned char>(10+55*pulse);
            track->bands[i*3+2]=static_cast<unsigned char>(5+35*pulse);
        }
        for(size_t i=0;i<4;++i){
            auto& deck=booth.decks[i];
            deck.show(track);
            deck.wave.loopActive=deck.overview.loopActive=true;
            deck.wave.loopStart=deck.overview.loopStart=.5;
            deck.wave.loopEnd=deck.overview.loopEnd=2.5;
            deck.wave.hotCues[0]=deck.overview.hotCues[0]=1.0;
            deck.wave.loopInMark=deck.overview.loopInMark=.25;
            deck.wave.position=deck.overview.position=.2;
            if(!rasterSetting.isEmpty())deck.wave.rasterEnabled=rasterSetting!="0";
            mainRaster=deck.wave.rasterEnabled;
        }
        booth.getTopLevelComponent()->toFront(true);
        booth.getTopLevelComponent()->setAlwaysOnTop(true);
        booth.startSimulation(output.withFileExtension("ipc.json"),4,true);
        instrument(true);
        processes.setActive(false);
        startTimer(20);
    }
    ~WaveWindowProfile()override{stopTimer();instrument(false);processes.setActive(false);}
};
