#pragma once
#include "ProgrammeOutput.h"
#include "EngineFileHost.h"
#include "EngineHealth.h"
#include "ProgrammeRecorder.h"
#include "NativeTiming.h"
#if defined(SYZYGY_SOURCE_ONLY)
#include "SourceDeviceCallback.h"
#include "DeckPcmCache.h"
#endif
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace syzygy {
// The standard build uses the pinned engine process. The source-only build
// also has an explicit software output for desktop acceptance.
class LiveEngine {
public:
    ProgrammeRecorder recorder;
    ProgrammeOutput programmeOutput;
    struct Position {double pos=0;bool playing=false;juce::int64 hostNs=0;int trackId=0;};
    struct State {EngineHealth health;bool ready=false;juce::String error,device;int channels=0;double rate=48000,peak=0,programmePeak=0,mainsPeak=0;juce::int64 programmeFrames=0;uint64_t positionReports=0;std::array<Position,4> decks;std::array<double,4> channelPeaks{},channelInputs{};juce::var positionDiagnostic,deviceHello;std::array<NativeServoSample,4> servoLatest;uint64_t servoSamples=0,servoDropped=0,anchorSamples=0,anchorDropped=0;std::array<NativeAnchorSample,4> anchorLatest;};
    static juce::int64 monoNs(){return static_cast<juce::int64>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
    LiveEngine()=default;
    ~LiveEngine(){stop();}
    LiveEngine(const LiveEngine&)=delete;
    State snapshot(){std::scoped_lock lock(stateMutex);return state;}
    juce::int64 nowNs(){return monoNs()+offsetNs.load();}
    bool running()const{return active.load();}
    bool renderClockReady(){
        std::scoped_lock lock(stateMutex);
       #if defined(SYZYGY_SOURCE_ONLY)
        if(source){const auto now=monoNs();return nativeRenderClockReady(frameAnchor)&&sourceClock.at(now,now).has_value();}
       #endif
        return nativeRenderClockReady(frameAnchor);
    }
    int expectedTrackId(size_t deck)const{return expectedTracks[deck].load();}
    std::deque<NativeServoSample> takeServoSamples(){std::scoped_lock lock(stateMutex);std::deque<NativeServoSample> result;result.swap(servoQueue);return result;}
    std::deque<NativeAnchorSample> takeAnchorSamples(){std::scoped_lock lock(stateMutex);std::deque<NativeAnchorSample> result;result.swap(anchorQueue);return result;}
    void captureProtocolTrace(bool on){protocolTraceEnabled=on;}
    juce::Array<juce::var> protocolTrace(){std::scoped_lock lock(stateMutex);juce::Array<juce::var> rows;for(const auto& row:protocolRows)rows.add(row.clone());return rows;}
    void observeTap(bool on){tapObservation=on;}
    // Bounded diagnostic tap is mono programme-left. Stereo verification
    // must use ProgrammeRecorder, which retains both actual output channels.
    void beginProgrammeCapture(){std::scoped_lock lock(stateMutex);capturedProgramme.clear();captureProgramme=true;}
    std::vector<float> programmeCapture(){std::scoped_lock lock(stateMutex);captureProgramme=false;return capturedProgramme;}
    void start(const juce::File& engine, bool simulation=false, juce::StringArray simulationArgs={},juce::String device={}) {
        stop();state={};servoQueue.clear();anchorQueue.clear();frameAnchor={};for(auto& id:expectedTracks)id=0;offsetNs=0;offsets.clear();for(auto& p:probeSent)p=0;
        ++protocolEpoch;
        // A test stub can only be selected explicitly by the bounded CLI tests.
        if(!simulation){
            if constexpr(EngineFileHost::sourceOnly)
                throw std::runtime_error("This source-only build supports file rendering. Live audio is unavailable.");
            else
                EngineFileHost verified(engine);
        }
       #if JUCE_WINDOWS
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};HANDLE inputRead=nullptr,outputWrite=nullptr;
        if(!CreatePipe(&inputRead,&inputWrite,&security,0)||!CreatePipe(&outputRead,&outputWrite,&security,0)){
            closeHandle(inputRead);closeHandle(inputWrite);closeHandle(outputRead);closeHandle(outputWrite);throw std::runtime_error("Cannot create engine pipes");}
        SetHandleInformation(inputWrite,HANDLE_FLAG_INHERIT,0);SetHandleInformation(outputRead,HANDLE_FLAG_INHERIT,0);
        STARTUPINFOW startup{};startup.cb=sizeof(startup);startup.dwFlags=STARTF_USESTDHANDLES;
        startup.hStdInput=inputRead;startup.hStdOutput=outputWrite;startup.hStdError=outputWrite;
        PROCESS_INFORMATION info{};juce::String command=engine.getFullPathName().quoted();
        for(const auto& a:simulationArgs)command+=" "+a.quoted();
        if(!simulation&&!device.isEmpty())command+=" --device "+device.quoted();
        auto wide=command.toWideCharPointer();std::vector<wchar_t> line(wide,wide+std::wcslen(wide)+1);
        const bool created=CreateProcessW(engine.getFullPathName().toWideCharPointer(),line.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,nullptr,&startup,&info)!=FALSE;
        closeHandle(inputRead);closeHandle(outputWrite);
        if(!created){closeHandle(inputWrite);closeHandle(outputRead);throw std::runtime_error("Cannot launch native engine");}
        process=info.hProcess;job=CreateJobObjectW(nullptr,nullptr);JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if(!job||!SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,sizeof(limits))||!AssignProcessToJobObject(job,process)){
            TerminateProcess(process,1);CloseHandle(info.hThread);closeHandle(process);closeHandle(job);closeHandle(inputWrite);closeHandle(outputRead);throw std::runtime_error("Cannot supervise native engine lifetime");}
        ResumeThread(info.hThread);CloseHandle(info.hThread);intentionalStop=false;active=true;
        writer=std::thread([this]{writeLoop();});reader=std::thread([this]{readLoop();});
        // Existing client mapping: median of ten host-minus-midpoint probes.
        for(int i=1;i<=10;++i)enqueue([this,i]{probeSent[static_cast<size_t>(i-1)]=monoNs();writeJson(object({{"t","time"},{"id",i}}));});
       #else
        juce::ignoreUnused(engine,simulation,simulationArgs);throw std::runtime_error("Live process adapter currently requires Windows");
       #endif
    }
   #if defined(SYZYGY_SOURCE_ONLY)
    void startSourceSoftware(bool testRoom=false,bool measuredCallback=false) {
        stop();
        const auto driver=measuredCallback?SourceDriver::measuredTest:testRoom?SourceDriver::scheduledTest:SourceDriver::software;
        startSourceGraph("Source engine / software output",4,48000,driver);
    }

    static constexpr std::size_t sourcePcmBudgetForMemory(int memoryMiB) noexcept {
        return static_cast<std::size_t>(std::clamp(memoryMiB/8,512,2048))*1024*1024;
    }
    static std::size_t systemSourcePcmBudget() noexcept {
        static const auto bytes=sourcePcmBudgetForMemory(juce::SystemStats::getMemorySizeInMegabytes());
        return bytes;
    }
    std::size_t sourcePcmBudget() const noexcept {
        return sourcePcmBudgetForTest?sourcePcmBudgetForTest:systemSourcePcmBudget();
    }
    // Probe-only lower cap; it feeds the same SourcePlayback budget as
    // production so Booth admission and the native engine see one limit.
    void setSourcePcmBudgetForTest(std::size_t bytes){sourcePcmBudgetForTest=bytes;}

    static constexpr std::size_t sourcePcmDecodeLimit=2ull*1024*1024*1024;
    static const char* sourceFormatError(juce::int64 frames,double rate,int channels,
                                         std::size_t limit=sourcePcmDecodeLimit) noexcept {
        if(frames<4)return "Track needs at least four audio frames";
        if(channels<1||channels>2)return "Native decks require mono or stereo audio";
        if(!std::isfinite(rate)||rate<8000||rate>192000)return "Native deck sample rate must be 8–192 kHz";
        if(frames>static_cast<juce::int64>(limit/(sizeof(float)*channels)))
            return "Decoded track exceeds the supported audio size";
        return nullptr;
    }

    juce::int64 sourcePcmResidentBytes() const noexcept {
        return static_cast<juce::int64>(sourcePcmBytes.load(std::memory_order_relaxed));
    }
    juce::int64 sourceDiskMissedBlocks() const noexcept {
        return static_cast<juce::int64>(diskMisses.load(std::memory_order_relaxed));
    }
    int sourcePcmPreparingDeck() const noexcept {
        return sourcePreparingDeck.load(std::memory_order_relaxed);
    }

    static int preferredSourceChannels(int available,int requested,bool automatic) noexcept {
        return automatic?(available>=4?4:2):requested;
    }
    void startSourceDevice(juce::String name,int channels,bool automatic=false) {
        stop();
        try {
            sourceType=sourceAudioDeviceType();
            if(!sourceType)throw std::runtime_error("No JUCE source output backend for this platform");
            sourceType->scanForDevices();
            const auto names=sourceType->getDeviceNames(false);
            if(name.isEmpty())name=names[sourceType->getDefaultDeviceIndex(false)];
            if(name.isEmpty()||!names.contains(name))throw std::runtime_error("Selected audio output is unavailable");
            sourceDevice.reset(sourceType->createDevice(name,{}));
            if(!sourceDevice)throw std::runtime_error("Cannot create selected JUCE audio output");
            const auto available=sourceDevice->getOutputChannelNames().size();
            channels=preferredSourceChannels(available,channels,automatic);
            if(available<channels)
                throw std::runtime_error(channels==4?"Private CUE needs a four-channel output":"Stereo output needs two channels");
            juce::BigInteger mask;
            const auto openChannels=[&]{
                mask.clear();
                mask.setRange(0,channels,true);
                return sourceDevice->open({},mask,0,0);
            };
            auto error=openChannels();
            if(automatic&&channels==4&&(error.isNotEmpty()||sourceDevice->getActiveOutputChannels()!=mask)){
                sourceDevice->close();
                channels=2;
                error=openChannels();
            }
            if(error.isNotEmpty())throw std::runtime_error(error.toStdString());
            const auto rate=sourceDevice->getCurrentSampleRate();
            if(sourceDevice->getActiveOutputChannels()!=mask || !std::isfinite(rate) || rate<8000 || rate>192000)
                throw std::runtime_error("The device did not provide the requested channels and a supported sample rate");
            startSourceGraph(name,channels,rate,SourceDriver::device);
            sourceDevice->start(sourceCallback.get());
            if(const auto* reason=sourceCallback->faultMessage())throw std::runtime_error(reason);
            if(!sourceDevice->isPlaying())
                throw std::runtime_error("The selected audio device did not start");
            auto configuration=sourceDeviceConfiguration(sourceDevice->getTypeName(),rate,
                sourceDevice->getCurrentBufferSizeSamples(),sourceDevice->getOutputLatencyInSamples());
            std::scoped_lock lock(stateMutex);
            state.deviceHello=std::move(configuration);
        } catch(...) {
            stop();
            throw;
        }
    }

    static juce::StringArray sourceDeviceNames() {
       #if JUCE_WINDOWS
        struct COMScope {
            HRESULT result=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            ~COMScope(){if(SUCCEEDED(result))CoUninitialize();}
        } com;
       #endif
        auto type=sourceAudioDeviceType();
        if(!type)return {};
        type->scanForDevices();
        return type->getDeviceNames(false);
    }

    bool interruptSoftwareOutputForTest() noexcept {
        if (!sourceCallback || sourceDevice) return false;
        sourceCallback->audioDeviceStopped();
        return true;
    }

    bool sourceClassicActive(std::size_t deck) {
        std::scoped_lock lock(stateMutex);
        return sourceClassic[deck];
    }

    bool sourceJogging(std::size_t deck) {
        std::scoped_lock lock(stateMutex);
        return sourceJog[deck];
    }

    double sourcePhonesPeak() {
        std::scoped_lock lock(stateMutex);
        return phonesPeak;
    }

private:
    enum class SourceDriver { software, scheduledTest, measuredTest, device, manualTest };

    void startSourceGraph(const juce::String& name,int channels,double rate,SourceDriver driver,
                          std::size_t pcmBudget=0) {
        if(pcmBudget==0)pcmBudget=sourcePcmBudget();
        {
            std::scoped_lock lock(stateMutex);
            state = {};
            state.device = name;
            state.channels = channels;
            state.rate = rate;
            phonesPeak = 0;
            sourceClassic = {};
            sourceJog = {};
            sourceClock = {};
            frameAnchor = {};
            servoQueue.clear();
            anchorQueue.clear();
        }
        for(auto& id : expectedTracks) id = 0;
        ++protocolEpoch;
        offsetNs = 0;
        source = std::make_unique<experimental::SourcePlayback>(rate, pcmBudget);
        sourceCallback = std::make_unique<SourceDeviceCallback>(*source,channels,rate,recorder,programmeOutput);
        sourcePcmLimit = pcmBudget;
        diskMisses.store(0,std::memory_order_relaxed);
        sourceTracks = {};
        sourceTrackBytes = {};
        sourceInstallDeadline.reset();
        sourceStrips = {};
        sourceMonitor = {};
        sourceFx = {};
        intentionalStop = false;
        active = true;
        try {
            writer = std::thread([this]{writeLoop();});
            sourceLoader = std::thread([this]{prepareSourceLoop();});
            if(driver!=SourceDriver::manualTest)reader = std::thread([this,driver]{sourceLoop(driver);});
        } catch(...) {
            stop();
            throw;
        }
    }
public:
   #endif
    void send(juce::var message){enqueue([this,message=std::move(message)]{writeJson(message);});}
    void command(juce::var message,double delaySec=0){
        // Stamp when the action is issued, not later when a PCM packet yields
        // the writer. Position and timestamp must describe the same instant.
        if(auto* o=message.getDynamicObject())if(!o->hasProperty("at_ns"))o->setProperty("at_ns",nowNs()+static_cast<juce::int64>(delaySec*1e9));
        enqueue([this,message=std::move(message)]{writeJson(message);});}
    void unload(int deck){expectedTracks[static_cast<size_t>(deck)]=0;++epochs[static_cast<size_t>(deck)];send(object({{"t","unload"},{"deck",deck}}));}
    void load(int deck,juce::File pcm,juce::int64 frames,double rate,int channels,std::shared_ptr<void> owner,std::function<void(bool)> done){
        auto upload=std::make_shared<Upload>();upload->deck=deck;upload->epoch=++epochs[static_cast<size_t>(deck)];
        upload->pcm=pcm;upload->frames=frames;upload->rate=rate;upload->channels=channels;upload->owner=std::move(owner);upload->done=std::move(done);
        enqueue([this,upload]{uploadChunk(upload);});
    }
    void stop(){
        intentionalStop=true;
       #if defined(SYZYGY_SOURCE_ONLY)
        if(source||sourceDevice||sourceType){
            {std::scoped_lock lock(queueMutex);active = false;}
            wake.notify_all();
            sourceWake.notify_all();
           #if JUCE_WINDOWS
            if(sourceLoader.joinable())CancelSynchronousIo(sourceLoader.native_handle());
           #endif
            if(sourceDevice){
                sourceDevice->stop();
                sourceDevice->close();
            }
            if(sourceLoader.joinable()) sourceLoader.join();
            if(writer.joinable()) writer.join();
            if(reader.joinable()) reader.join();
            // Any remaining requests are completed by Upload on destruction.
            sourceRequests.clear();
            sourcePrepared.reset();
            sourceCallback.reset();
            if(source){
                source->requestStop();
                source->finishStop();
                source.reset();
                sourcePcmBytes.store(0,std::memory_order_relaxed);
            }
            sourceDevice.reset();
            sourceType.reset();
        }
       #endif
        programmeOutput.stop();
       #if JUCE_WINDOWS
        if(active){send(object({{"t","quit"}}));if(process)WaitForSingleObject(process,300);}
        active=false;wake.notify_all();
        if(process && WaitForSingleObject(process,0)==WAIT_TIMEOUT)TerminateProcess(process,1);
        if(reader.joinable())CancelSynchronousIo(reader.native_handle());
        if(writer.joinable())CancelSynchronousIo(writer.native_handle());
        if(writer.joinable())writer.join();if(reader.joinable())reader.join();
        closeHandle(inputWrite);closeHandle(outputRead);closeHandle(process);closeHandle(job);
       #endif
        // Release abandoned upload owners/callbacks outside the queue mutex.
        std::deque<std::function<void()>> abandoned;
        {std::scoped_lock lock(queueMutex);abandoned.swap(queue);}
        abandoned.clear();
    }
private:
    struct Upload {
        int deck=0,channels=0,id=0;uint64_t epoch=0;juce::int64 frames=0,offset=0;double rate=0;
        juce::File pcm;std::shared_ptr<void> owner;std::function<void(bool)> done;
        std::unique_ptr<juce::FileInputStream> input;
        std::array<char,16384*4> block;
        // Every accepted or rejected load has exactly one terminal callback,
        // including a task discarded before the writer ever gets to execute it.
        std::atomic_bool completed=false;
        void finish(bool ok)noexcept{
            if(completed.exchange(true))return;
            auto callback=std::move(done);
            try{if(callback)callback(ok);}catch(...){/* Client callbacks cannot escape destruction or kill the IPC worker. */}
        }
        ~Upload(){finish(false);}
    };
    void uploadChunk(const std::shared_ptr<Upload>& u){
        if(!active||u->epoch!=epochs[static_cast<size_t>(u->deck)]){u->finish(false);return;}
        try{
           #if defined(SYZYGY_SOURCE_ONLY)
            if(source){queueSourceLoad(u);return;}
           #endif
            if(!u->input){u->input=std::make_unique<juce::FileInputStream>(u->pcm);if(!u->input->openedOk())throw std::runtime_error("Cannot read decoded PCM");
                u->id=++nextTrack;expectedTracks[static_cast<size_t>(u->deck)]=u->id;writeJson(object({{"t","alloc"},{"deck",u->deck},{"id",u->id},{"frames",u->frames},{"rate",u->rate}}));}
            const auto count=static_cast<int>(std::min<juce::int64>(16384,u->frames-u->offset));
            writeJson(object({{"t","patch"},{"deck",u->deck},{"tid",u->id},{"off",u->offset},{"frames",count},{"channels",u->channels}}));
            for(int c=0;c<u->channels;++c){u->input->setPosition((u->frames*c+u->offset)*4);
                if(u->input->read(u->block.data(),count*4)!=count*4)throw std::runtime_error("Truncated decoded PCM");write(u->block.data(),static_cast<size_t>(count*4));}
            u->offset+=count;
            // Controls can run between complete packets. Never insert JSON in
            // the middle of a planar payload, and never monopolise the writer
            // with an entire track while another deck is playing.
            if(u->offset<u->frames)enqueue([this,u]{uploadChunk(u);});else u->finish(true);
        }catch(const std::exception& e){fail(e.what());u->finish(false);}
    }
   #if defined(SYZYGY_SOURCE_ONLY)
    friend struct SourcePcmRetirementTest;
    friend struct SourcePreparationTest;
    std::atomic<std::size_t> sourcePcmBytes{0};
    std::atomic<std::uint64_t> diskMisses{0};
    std::size_t sourcePcmBudgetForTest=0;
    std::atomic<int> sourcePreparingDeck{-1};
    std::unique_ptr<juce::AudioIODeviceType> sourceType;
    std::unique_ptr<juce::AudioIODevice> sourceDevice;
    std::unique_ptr<SourceDeviceCallback> sourceCallback;
    std::unique_ptr<experimental::SourcePlayback> source;
    std::array<std::uint64_t,4> sourceTracks;
    std::array<std::size_t,4> sourceTrackBytes{}; // source writer only
    std::size_t sourcePcmLimit=0;
    std::optional<std::chrono::steady_clock::time_point> sourceInstallDeadline; // source writer only
    std::array<experimental::SourcePlayback::Strip,4> sourceStrips;
    experimental::SourcePlayback::Monitor sourceMonitor;
    experimental::SourcePlayback::Fx sourceFx;
    double phonesPeak = 0; // stateMutex
    experimental::SourceFrameClock sourceClock; // stateMutex
    std::array<bool,4> sourceClassic{},sourceJog{}; // stateMutex

    struct SourcePreparedLoad {
        std::shared_ptr<Upload> upload;
        experimental::ValidatedDeckPcm pcm;
    };
    // At most one pending request per deck and one PCM payload outside the engine.
    // The slot remains occupied until the writer finishes installing the payload.
    std::deque<std::shared_ptr<Upload>> sourceRequests; // queueMutex
    std::optional<SourcePreparedLoad> sourcePrepared;  // queueMutex
    std::condition_variable sourceWake;
    std::thread sourceLoader;

    bool currentSourceLoad(const Upload& upload) const {
        return active && upload.epoch==epochs[static_cast<std::size_t>(upload.deck)];
    }

    void queueSourceLoad(const std::shared_ptr<Upload>& upload) {
        std::shared_ptr<Upload> superseded;
        {
            std::scoped_lock lock(queueMutex);
            if(!currentSourceLoad(*upload))return;
            const auto prior=std::find_if(sourceRequests.begin(),sourceRequests.end(),
                                         [&](const auto& item){return item->deck==upload->deck;});
            if(prior!=sourceRequests.end()){
                superseded=std::move(*prior);
                sourceRequests.erase(prior);
            }
            upload->id=++nextTrack;
            sourceRequests.push_back(upload);
        }
        if(superseded)superseded->finish(false);
        sourceWake.notify_one();
    }

    experimental::ValidatedDeckPcm prepareSource(const Upload& upload) {
        if(!currentSourceLoad(upload))return {};
        const auto frames = upload.frames;
        const auto channels = upload.channels;
        if(sourceFormatError(frames,upload.rate,channels) ||
           upload.pcm.getSize() != frames * channels * static_cast<juce::int64>(sizeof(float)))return {};
        juce::FileInputStream input(upload.pcm);
        if(!input.openedOk())return {};
        auto pcm = std::make_unique<experimental::PreparedDeckPcm>();
        pcm->identity = static_cast<std::uint64_t>(upload.id);
        pcm->sampleRate = upload.rate;
        if(DeckPcmCache::streams(static_cast<std::size_t>(frames),channels)){
            pcm->disk=std::make_unique<DeckPcmCache>(upload.pcm,static_cast<std::size_t>(frames),channels,upload.owner);
            return currentSourceLoad(upload)?experimental::ValidatedDeckPcm::validate(std::move(pcm))
                :experimental::ValidatedDeckPcm{};
        }
        const std::array lanes{&pcm->left,&pcm->right};
        std::array<float,16384> samples;
        for(int channel=0;channel<channels;++channel){
            auto& lane=*lanes[static_cast<std::size_t>(channel)];
            lane.reserve(static_cast<std::size_t>(frames));
            while(lane.size()<static_cast<std::size_t>(frames)){
                if(!currentSourceLoad(upload))return {};
                const auto count=std::min(samples.size(),static_cast<std::size_t>(frames)-lane.size());
                const auto bytes=static_cast<int>(count*sizeof(float));
                if(input.read(samples.data(),bytes)!=bytes)return {};
                lane.insert(lane.end(),samples.begin(),samples.begin()+static_cast<std::ptrdiff_t>(count));
            }
        }
        return currentSourceLoad(upload)?experimental::ValidatedDeckPcm::validate(std::move(pcm))
                                        :experimental::ValidatedDeckPcm{};
    }

    void prepareSourceLoop() {
        for(;;){
            std::shared_ptr<Upload> upload;
            {
                std::unique_lock lock(queueMutex);
                sourceWake.wait(lock,[this]{return !active||(!sourceRequests.empty()&&!sourcePrepared);});
                if(!active)return;
                upload=std::move(sourceRequests.front());
                sourceRequests.pop_front();
                sourcePreparingDeck.store(upload->deck,std::memory_order_relaxed);
            }
            struct PreparingScope {
                std::atomic<int>& deck;
                ~PreparingScope(){deck.store(-1,std::memory_order_relaxed);}
            } preparing{sourcePreparingDeck};
            experimental::ValidatedDeckPcm pcm;
            try{pcm=prepareSource(*upload);}catch(const std::exception&){upload->finish(false);continue;}
            if(!pcm.get()||!currentSourceLoad(*upload)){upload->finish(false);continue;}
            try{
                std::scoped_lock lock(queueMutex);
                if(!active)break;
                if(queue.size()>=256)continue;
                // Preserve ordering with controls already accepted by the writer.
                queue.emplace_back([this]{installPendingSource();});
                sourcePrepared.emplace(SourcePreparedLoad{std::move(upload),std::move(pcm)});
            }catch(const std::exception&){continue;}
            wake.notify_one();
        }
    }

    void installPendingSource() {
        auto pending=[this]{
            std::scoped_lock lock(queueMutex);
            return std::move(*sourcePrepared);
        }();
        try{
            if(waitForSourceRetirement(pending)){
                std::scoped_lock lock(queueMutex);
                *sourcePrepared=std::move(pending);
                return;
            }
            installSource(std::move(pending));
        }catch(const std::exception&){}
        sourceInstallDeadline.reset();
        {
            std::scoped_lock lock(queueMutex);
            sourcePrepared.reset();
        }
        sourceWake.notify_one();
    }

    static std::size_t pcmAllocationBytes(const experimental::ValidatedDeckPcm& prepared) noexcept {
        const auto* pcm=prepared.get();
        return pcm->residentBytes();
    }

    bool waitForSourceRetirement(const SourcePreparedLoad& pending) {
        if(!currentSourceLoad(*pending.upload))return false;
        source->collect();
        const auto bytes=pcmAllocationBytes(pending.pcm);
        if(bytes+source->residentBytes()<=sourcePcmLimit)return false;
        auto intendedBytes=bytes;
        for(const auto activeBytes:sourceTrackBytes)intendedBytes+=activeBytes;
        if(intendedBytes>sourcePcmLimit)return false;
        // An accepted unload or supersession still has a render lease.
        // Keep the one prepared payload and let the writer serve controls.
        const auto now=std::chrono::steady_clock::now();
        if(!sourceInstallDeadline)sourceInstallDeadline=now+std::chrono::milliseconds(250);
        return now<*sourceInstallDeadline;
    }

    void installSource(SourcePreparedLoad prepared) {
        const auto& upload=prepared.upload;
        if(!currentSourceLoad(*upload)){upload->finish(false);return;}
        const auto deck=static_cast<std::size_t>(upload->deck);
        const auto bytes=pcmAllocationBytes(prepared.pcm);
        const auto epoch = source->loadValidated(deck,std::move(prepared.pcm));
        sourcePcmBytes.store(source->residentBytes(),std::memory_order_relaxed);
        if(!epoch){upload->finish(false);return;}
        sourceTracks[deck] = epoch;
        sourceTrackBytes[deck] = bytes;
        expectedTracks[deck] = upload->id;
        upload->finish(true);
    }

    void sourceCommand(const juce::var& m) {
        const auto kind = m["t"].toString();
        if (kind == "crossfader") {
            const auto* values = m["gains"].getArray();
            if (!values || values->size() != 4)
                throw std::runtime_error("Source crossfader requires four channel gains");
            CrossfaderGains gains{};
            for (int i = 0; i < values->size(); ++i)
                gains[static_cast<std::size_t>(i)] = static_cast<double>((*values)[i]);
            if (!source->crossfader(gains))
                throw std::runtime_error("Source crossfader queue rejected a control");
            return;
        }
        if(kind=="grid"){
            const double bps=m["bps"];
            if(std::isfinite(bps)&&bps>0){
                sourceFx.beatSeconds=std::clamp(1/bps,.15,3.);
                const auto deadline=sourceDeadline(m);
                const double phase=m["phase"];
                if(deadline.frame&&std::isfinite(phase)){
                    sourceFx.gridFrame=deadline.frame;
                    sourceFx.phase=phase+deadline.preStartSeconds/sourceFx.beatSeconds;
                }
                submitSourceFx();
            }
            return;
        }
        const int deck = m.hasProperty("deck") ? static_cast<int>(m["deck"]) : -1;
        if(deck>=0 && deck<4){
            const auto i = static_cast<std::size_t>(deck);
            auto& epoch = sourceTracks[i];
            if(kind=="unload"){
                if(!source->unload(i))throw std::runtime_error("Source unload queue is full");
                epoch = 0;
                sourceTrackBytes[i] = 0;
            }else if(kind=="trim" && epoch){
                if(!source->setClockTrim(i,epoch,m["value"]))
                    throw std::runtime_error("Source clock trim was rejected");
            }else if(kind=="mt" && epoch){
                if(!source->setMasterTempo(i,epoch,static_cast<bool>(m["on"])))
                    throw std::runtime_error("Source Master Tempo command was rejected");
            }else if(kind=="loop" && epoch){
                if(!source->setLoop(i,epoch,static_cast<bool>(m["active"]),m["startSec"],m["endSec"],sourceDeadline(m)))
                    throw std::runtime_error("Source loop command was rejected");
            }else if(kind=="jog" && epoch){
                if(!source->jog(i,epoch,m["active"],m["scratch"],m["hand"],m["deadStop"]))
                    throw std::runtime_error("Source jog command was rejected");
            }else if(kind=="jogmode" && epoch){
                if(!source->setCdjMode(i,epoch,m["cdj"]))
                    throw std::runtime_error("Source jog mode command was rejected");
            }else if(kind=="transport" && epoch){
                experimental::SourcePlayback::Transport plan;
                plan.position = m["pos"];
                plan.rate = m["rate"];
                plan.playing = m["playing"];
                if(!source->transport(i,epoch,plan,sourceDeadline(m)))
                    throw std::runtime_error("Source transport was rejected");
            }
            return;
        }
        if(kind!="param")return;
        const auto node = m["node"].toString(), name = m["name"].toString();
        const double value = m["value"];
        if(node=="fx"){
            using Mode=experimental::BeatDelay::Mode;
            if(name=="fx"){
                constexpr std::array available{Mode::delay,Mode::echo,Mode::pingPong,Mode::spiral,
                    Mode::helix,Mode::reverb,Mode::shimmer,Mode::flanger,Mode::phaser,Mode::filter,
                    Mode::trans,Mode::roll,Mode::pitch,Mode::vinylBrake,Mode::tripletFilter,Mode::tripletRoll,Mode::mobius};
                sourceFx.mode=value>=0&&value<available.size()&&std::floor(value)==value
                    ?available[static_cast<std::size_t>(value)]:Mode::bypass;
            }
            else if(name=="on")sourceFx.on=value>=.5;
            else if(name=="beats")sourceFx.beats=value;
            else if(name=="depth")sourceFx.depth=value;
            else if(name=="timeMul")sourceFx.time=value;
            else if(name=="fLow"||name=="fMid"||name=="fHi")
                setSourceFxBit(sourceFx.bands,name=="fLow"?0:name=="fMid"?1:2,value>=.5);
            else return;
            submitSourceFx();
        }else if(name=="gain"&&(node=="masterFxSend"||
                    (node.length()==7&&node.startsWith("fxSend")&&node[6]>='0'&&node[6]<='3'))){
            setSourceFxBit(sourceFx.assignments,node=="masterFxSend"?4:node[6]-'0',value>=.5);
            submitSourceFx();
        }else if(node.length()==6 && node.startsWith("strip") && node[5]>='0' && node[5]<='3'){
            const auto i = static_cast<std::size_t>(node[5]-'0');
            auto& strip = sourceStrips[i];
            if(name=="trim")strip.trim=value;
            else if(name=="eqLo")strip.low=value;
            else if(name=="eqMidHi")strip.mid=value;
            else if(name=="eqHi")strip.high=value;
            else if(name=="fader")strip.fader=value;
            else if(name=="color")strip.colorAmount=value;
            else if(name=="colorParam")strip.colorParameter=value;
            else if(name=="colorOn")strip.colorOn=value>=.5;
            else if(name=="colorType"){
                using Color=experimental::ThreeBandChannelStrip::Color;
                constexpr std::array modes{Color::space,Color::dubEcho,Color::crush,Color::sweep,Color::noise,Color::filter};
                strip.color=value>=0&&value<modes.size()&&std::floor(value)==value
                    ?modes[static_cast<std::size_t>(value)]:Color::off;
            }else return;
            if(!source->channel(i,strip))throw std::runtime_error("Source mixer queue rejected a control");
        }else if(name=="gain"){
            if(node=="monitorGain")sourceMonitor.master=value;
            else if(node=="phones")sourceMonitor.phones=value;
            else if(node=="phonesCueBlend")sourceMonitor.mix=std::acos(std::clamp(value,0.,1.))*2/3.14159265358979323846;
            else if(node.length()==4 && node.startsWith("cue") && node[3]>='0' && node[3]<='3')
                sourceMonitor.cue[static_cast<std::size_t>(node[3]-'0')]=value>.5;
            else return;
            if(!source->monitor(sourceMonitor))throw std::runtime_error("Source monitoring queue rejected a control");
        }
    }

    experimental::SourcePlayback::Deadline sourceDeadline(const juce::var& command) {
        if(command["at_ns"].isVoid())return {};
        const auto stamp=static_cast<juce::int64>(command["at_ns"]);
        const auto now=monoNs();
        std::scoped_lock lock(stateMutex);
        double preStart=0;
        if(const auto frame=sourceClock.at(stamp,now,&preStart))
            return {*frame,static_cast<bool>(command["immediate"]),preStart};
        if(stamp>now)throw std::runtime_error("Source render clock is not ready for future commands");
        return {};
    }
    static void setSourceFxBit(unsigned& bits,int bit,bool enabled) noexcept {
        const auto mask=1u<<bit;
        if(enabled)bits|=mask;else bits&=~mask;
    }
    void submitSourceFx(){
        if(!source->effect(sourceFx))throw std::runtime_error("Source FX queue rejected a control");
    }

    void sourceLoop(SourceDriver driver) {
        constexpr int frames = 480;
        const bool software=driver!=SourceDriver::device;
        const bool scheduled=driver==SourceDriver::scheduledTest;
        const bool roomTiming=driver!=SourceDriver::software;
        std::array<std::array<float,frames>,4> lanes{};
        float* output[]{lanes[0].data(),lanes[1].data(),lanes[2].data(),lanes[3].data()};
        auto deadline = std::chrono::steady_clock::now();
        std::array<std::optional<std::uint64_t>,4> publishedJogLandings{};
        while(active){
            if(software){
                if(scheduled)sourceCallback->renderAt(output,4,frames,
                    std::chrono::duration_cast<std::chrono::nanoseconds>(deadline.time_since_epoch()).count());
                else sourceCallback->audioDeviceIOCallbackWithContext(nullptr,0,output,4,frames,{});
            }
            SourceDeviceCallback::Report report;
            bool fresh=false;
            while(sourceCallback->pop(report))fresh=true;
            if(fresh){
                std::scoped_lock lock(stateMutex);
                state.ready = true;
                state.peak = state.programmePeak = report.programme;
                state.mainsPeak = report.mains;
                std::copy(report.channelPeaks.begin(),report.channelPeaks.end(),state.channelPeaks.begin());
                std::copy(report.channelInputs.begin(),report.channelInputs.end(),state.channelInputs.begin());
                diskMisses.store(report.diskMissedBlocks,std::memory_order_relaxed);
                phonesPeak = report.phones;
                state.programmeFrames = static_cast<juce::int64>(report.frames);
                sourceClock=report.clock;
                const NativeFrameAnchor reportAnchor{report.clock.hostNs,static_cast<double>(report.clock.frame),state.rate,true};
                if(roomTiming)frameAnchor=reportAnchor;
                ++state.positionReports;
                for(std::size_t i=0;i<report.positions.size();++i){
                    const auto& p=report.positions[i];
                    state.decks[i]={p.seconds,p.playing,report.stamp,static_cast<int>(p.identity)};
                    sourceClassic[i]=p.classic;
                    sourceJog[i]=p.jogging;
                    if(p.identity&&p.jogLanding&&publishedJogLandings[i]!=p.jogLanding->frame){
                        const auto context=static_cast<double>(p.jogLanding->frame)/state.rate;
                        if(const auto host=nativeRenderHostNs(reportAnchor,context)){
                            const NativeAnchorSample sample{static_cast<int>(i),static_cast<int>(p.identity),
                                ++state.anchorSamples,p.jogLanding->position,context,*host,monoNs(),true};
                            state.anchorLatest[i]=sample;
                            if(anchorQueue.size()>=32){anchorQueue.pop_front();++state.anchorDropped;}
                            anchorQueue.push_back(sample);
                            publishedJogLandings[i]=p.jogLanding->frame;
                        }
                    }
                    if(roomTiming&&p.identity){
                        NativeServoSample sample;
                        sample.deck=static_cast<int>(i);sample.trackId=static_cast<int>(p.identity);
                        sample.sequence=p.playing?++state.servoSamples:state.servoSamples;
                        sample.position=p.seconds;sample.rawPosition=p.raw;
                        sample.contextSeconds=static_cast<double>(report.renderedFrame)/state.rate;
                        const auto& placement=p.placement;
                        sample.sourcePlacement={placement.requested,placement.applied,report.renderedFrame,placement.target,
                                                placement.landed,placement.preStartSeconds,placement.immediate};
                        sample.trim=p.trim;sample.renderHostNs=static_cast<double>(report.stamp);
                        sample.receivedMonoNs=monoNs();sample.jogging=p.jogging;sample.correlated=true;
                        // A paused platter can still move. Its raw location
                        // is needed for jog checkpoints, while only running
                        // decks participate in drift correction.
                        state.servoLatest[i]=sample;
                        if(p.playing){
                            if(servoQueue.size()>=256){servoQueue.pop_front();++state.servoDropped;}
                            servoQueue.push_back(sample);
                        }
                    }else if(roomTiming)state.servoLatest[i]={};
                }
            }
            if(const auto* reason=sourceCallback->faultMessage()){
                if(active)fail(juce::String(reason)+" Check AUDIO and press PLAY to retry.");
                break;
            }
            deadline+=std::chrono::milliseconds(software?10:4);
            if(!scheduled)deadline=std::max(deadline,std::chrono::steady_clock::now());
            std::this_thread::sleep_until(deadline);
        }
    }
   #endif
    std::atomic_bool protocolTraceEnabled=false;
    uint64_t protocolEpoch=0;
    std::deque<juce::var> protocolRows;
    void traceProtocol(const char* direction,const juce::var& message){
        if(!protocolTraceEnabled)return;
        auto row=object({{"direction",direction},{"epoch",static_cast<juce::int64>(protocolEpoch)},{"localNs",monoNs()},{"nativeNs",nowNs()},{"message",message.clone()}});
        std::scoped_lock lock(stateMutex);row.getDynamicObject()->setProperty("frameAnchorHostNs",frameAnchor.hostNs);row.getDynamicObject()->setProperty("frameAnchor",frameAnchor.frame);protocolRows.push_back(row);if(protocolRows.size()>96)protocolRows.pop_front();
    }
    std::atomic_bool active=false,intentionalStop=true;
    std::atomic_bool tapObservation=false;
    std::atomic_bool captureProgramme=false;
    std::vector<float> capturedProgramme;
    std::atomic<juce::int64> offsetNs=0;
    std::array<std::atomic<juce::int64>,10> probeSent{};
    std::array<std::atomic_uint64_t,4> epochs{};
    std::vector<juce::int64> offsets;
    int nextTrack=0;
    NativeFrameAnchor frameAnchor;
    std::array<std::atomic_int,4> expectedTracks{};
    std::deque<NativeServoSample> servoQueue;
    std::deque<NativeAnchorSample> anchorQueue;
    std::mutex stateMutex,queueMutex;
    State state;
    std::deque<std::function<void()>> queue;
    std::condition_variable wake;
    std::thread writer,reader;
   #if JUCE_WINDOWS
    HANDLE process=nullptr,inputWrite=nullptr,outputRead=nullptr,job=nullptr;
    static void closeHandle(HANDLE& h){if(h){CloseHandle(h);h=nullptr;}}
   #endif
    void fail(juce::String error){if(!intentionalStop.load()){recorder.sourceFailed();programmeOutput.sourceFailed();}std::scoped_lock lock(stateMutex);state.error=error;state.ready=false;}
    void enqueue(std::function<void()> task){if(!active)return;{std::scoped_lock lock(queueMutex);if(queue.size()>=256){fail("Engine control queue is full");return;}queue.push_back(std::move(task));}wake.notify_one();}
    void write(const void* data,size_t size){
       #if JUCE_WINDOWS
        const auto* bytes=static_cast<const char*>(data);
        while(size){DWORD sent=0;if(!WriteFile(inputWrite,bytes,static_cast<DWORD>(std::min<size_t>(size,65536)),&sent,nullptr)||!sent)throw std::runtime_error("Engine pipe closed");bytes+=sent;size-=sent;}
       #else
        juce::ignoreUnused(data,size);
       #endif
    }
    void writeJson(const juce::var& message){
        if(protocolTraceEnabled&&(message["t"].toString()=="transport"||message["t"].toString()=="loop"||message["t"].toString()=="jog"))
            traceProtocol("sent",message);
       #if defined(SYZYGY_SOURCE_ONLY)
        if(source){sourceCommand(message);return;}
       #endif
        const auto line=juce::JSON::toString(message,true)+"\n";
        write(line.toRawUTF8(),line.getNumBytesAsUTF8());
    }
    void writeLoop(){
       #if defined(SYZYGY_SOURCE_ONLY)
        using Clock = std::chrono::steady_clock;
        constexpr auto collectInterval = std::chrono::milliseconds(50);
        auto nextCollection = Clock::now() + collectInterval;
       #endif
        while(active){std::function<void()> task;{
            std::unique_lock lock(queueMutex);
            const auto ready=[this]{return !active||!queue.empty();};
           #if defined(SYZYGY_SOURCE_ONLY)
            if(source){
                wake.wait_until(lock,nextCollection,ready);
                if(!active)break;
                // A busy control queue must not delay reclaiming released PCM.
                if(Clock::now()>=nextCollection){
                    lock.unlock();
                    source->collect();
                    sourcePcmBytes.store(source->residentBytes(),std::memory_order_relaxed);
                    if(sourceInstallDeadline)installPendingSource();
                    nextCollection = Clock::now() + collectInterval;
                    continue;
                }
            }
           #endif
            wake.wait(lock,ready);
            if(!active)break;
            task=std::move(queue.front());queue.pop_front();
        }
        try{task();}catch(const std::exception& e){fail(e.what());}
    }}
    void message(const juce::var& m){const auto kind=m["t"].toString();
        if(kind=="deck"&&m["r"].toString()!="pos")traceProtocol("received",m);
        if(kind=="hello"){std::scoped_lock lock(stateMutex);state.deviceHello=m.clone();state.device=m["device"].toString();state.rate=m["rate"];state.channels=m["channels"];}
        else if(kind=="time") {const int id=static_cast<int>(m["id"]);if(id>=1&&id<=10){
            const auto sent=probeSent[static_cast<size_t>(id-1)].load();if(sent>0){offsets.push_back(static_cast<juce::int64>(m["host_ns"])-(sent+monoNs())/2);
                auto sorted=offsets;std::sort(sorted.begin(),sorted.end());offsetNs=sorted[sorted.size()/2];
                if(offsets.size()>=10){std::scoped_lock lock(stateMutex);state.ready=true;}}}}
        else if(kind=="pos"){std::scoped_lock lock(stateMutex);++state.positionReports;state.positionDiagnostic=m;frameAnchor={static_cast<juce::int64>(m["host_ns"]),static_cast<double>(m["frame"]),state.rate,state.ready};if(auto* ds=m["decks"].getArray())for(const auto& d:*ds){const int n=d["deck"];if(n>=0&&n<4)state.decks[static_cast<size_t>(n)]={static_cast<double>(d["pos"]),static_cast<bool>(d["playing"]),static_cast<juce::int64>(m["host_ns"]),static_cast<int>(d["id"])};}}
        else if(kind=="deck"&&m["r"].toString()=="pos"){
            std::scoped_lock lock(stateMutex);const int deck=m["deck"];if(deck>=0&&deck<4){const auto sample=nativeServoSample(m,frameAnchor,state.decks[static_cast<size_t>(deck)].trackId,state.servoSamples+1,monoNs());if(sample){++state.servoSamples;state.servoLatest[static_cast<size_t>(deck)]=*sample;if(servoQueue.size()>=256){servoQueue.pop_front();++state.servoDropped;}servoQueue.push_back(*sample);}}
        }
        else if(kind=="deck"&&m["r"].toString()=="anchored"){
            std::scoped_lock lock(stateMutex);const int deck=m["deck"];if(deck>=0&&deck<4){const auto sample=nativeAnchorSample(m,frameAnchor,state.decks[static_cast<size_t>(deck)].trackId,state.anchorSamples+1,monoNs());if(sample){++state.anchorSamples;state.anchorLatest[static_cast<size_t>(deck)]=*sample;if(anchorQueue.size()>=32){anchorQueue.pop_front();++state.anchorDropped;}anchorQueue.push_back(*sample);}}
        }
        else if(kind=="deck"){std::scoped_lock lock(stateMutex);state.health.observe(m);}
        else if(kind=="master"){std::scoped_lock lock(stateMutex);state.peak=std::max(static_cast<double>(m["peakL"]),static_cast<double>(m["peakR"]));}
        else if(kind=="meter"){const int channel=m["channel"];if(channel>=0&&channel<4){std::scoped_lock lock(stateMutex);state.channelPeaks[static_cast<size_t>(channel)]=static_cast<double>(m["peak"]);}}
    }
    void readLoop(){
       #if JUCE_WINDOWS
        std::vector<char> buffer;size_t binaryRemaining=0,frameBytes=0;char block[32768];std::array<char,16> frame{};bool isTap=false,discardFrame=false;
        while(active){DWORD count=0;
            if(!ReadFile(outputRead,block,sizeof(block),&count,nullptr)||!count){if(active&&!intentionalStop.load())fail("Native engine disconnected");break;}
            buffer.insert(buffer.end(),block,block+count);
            for(;;){if(binaryRemaining){const auto n=std::min(binaryRemaining,buffer.size());
                    if(isTap&&(tapObservation||recorder.running()||programmeOutput.consuming())){double programme=0,mains=0;juce::int64 frames=0;std::vector<float> captured;std::array<std::array<float,2048>,2> recording{};int recordFrames=0;
                        for(size_t i=0;i<n;++i){frame[frameBytes++]=buffer[i];if(frameBytes==16){frameBytes=0;if(discardFrame){discardFrame=false;continue;}std::array<float,4> v;std::memcpy(v.data(),frame.data(),16);
                            programme=std::max({programme,static_cast<double>(std::abs(v[0])),static_cast<double>(std::abs(v[1]))});mains=std::max({mains,static_cast<double>(std::abs(v[2])),static_cast<double>(std::abs(v[3]))});if(captureProgramme)captured.push_back(v[0]);++frames;
                            recording[0][static_cast<size_t>(recordFrames)]=v[0];recording[1][static_cast<size_t>(recordFrames++)]=v[1];if(recordFrames==2048){recorder.push(recording[0].data(),recording[1].data(),recordFrames);programmeOutput.push(recording[0].data(),recording[1].data(),recordFrames);recordFrames=0;}}}
                        if(recordFrames){recorder.push(recording[0].data(),recording[1].data(),recordFrames);programmeOutput.push(recording[0].data(),recording[1].data(),recordFrames);}
                        if(tapObservation){std::scoped_lock lock(stateMutex);state.programmePeak=std::max(state.programmePeak,programme);state.mainsPeak=std::max(state.mainsPeak,mains);state.programmeFrames+=frames;
                            if(captureProgramme&&capturedProgramme.size()<96000){const auto captureCount=std::min(captured.size(),96000-capturedProgramme.size());capturedProgramme.insert(capturedProgramme.end(),captured.begin(),captured.begin()+static_cast<ptrdiff_t>(captureCount));}}}
                    else if(isTap){frameBytes=(frameBytes+n)%16;discardFrame=frameBytes!=0;}
                    buffer.erase(buffer.begin(),buffer.begin()+static_cast<ptrdiff_t>(n));binaryRemaining-=n;if(binaryRemaining)break;}
                const auto end=std::find(buffer.begin(),buffer.end(),'\n');if(end==buffer.end()){if(buffer.size()>1048576){fail("Oversized engine response");active=false;}break;}
                const auto size=static_cast<int>(end-buffer.begin());juce::var m;const auto parsed=juce::JSON::parse(juce::String::fromUTF8(buffer.data(),size),m);buffer.erase(buffer.begin(),end+1);
                if(parsed.failed())continue;const auto kind=m["t"].toString();if(kind=="tap"||kind=="mic"){
                    const int frames=m["frames"];if(frames<0||frames>480000){fail("Invalid engine PCM frame count");active=false;break;}isTap=kind=="tap";frameBytes=0;discardFrame=false;binaryRemaining=static_cast<size_t>(frames)*(isTap?16:4);
                }else message(m);
            }
        }
       #endif
    }
};
}
