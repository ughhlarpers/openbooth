#pragma once
#include "EngineFileHost.h"
#include <array>
#include <juce_audio_formats/juce_audio_formats.h>
#include <atomic>
#include <thread>
#include <cmath>
namespace syzygy {
// One producer (native IPC reader), one disk consumer. The producer never waits
// for disk or locks the audio engine. Overflow is an explicit recording failure.
class ProgrammeRecorder {
    static constexpr int capacity=262144;
    juce::AbstractFifo fifo{capacity};
    juce::AudioBuffer<float> samples;
    juce::WaitableEvent wake;
    std::thread disk;
    std::atomic<bool> active{false},stopping{false};
    std::atomic<unsigned> producers{0};
    std::atomic<uint64_t> epoch{0};
    std::atomic<juce::int64> accepted{0},written{0},dropped{0},firstDropMonoNs{0},lastDropMonoNs{0},firstDropUnixMs{0},lastDropUnixMs{0},maxDiskGapMs{0},diskLastWriteMonoMs{0},queueReadyAtDrop{0},queueFreeAtDrop{0};
    std::atomic<juce::int64> openUnixMs{0},closedUnixMs{0},lastWriteUnixMs{0},lastFrameContentUnixMs{0};
    std::atomic<double> frameRate{0};
    std::atomic<int> fault{0};
    void noteDrop(juce::int64 count){const auto mono=static_cast<juce::int64>(juce::Time::getMillisecondCounterHiRes()*1000.);const auto unix=juce::Time::getCurrentTime().toMilliseconds();
        if(firstDropMonoNs.load()==0){firstDropMonoNs=mono;firstDropUnixMs=unix;}lastDropMonoNs=mono;lastDropUnixMs=unix;queueReadyAtDrop=fifo.getNumReady();queueFreeAtDrop=fifo.getFreeSpace();dropped+=count;}
    void fail(int reason,juce::int64 count=0,bool signalConsumer=true){int expected=0;fault.compare_exchange_strong(expected,reason);if(count>0)noteDrop(count);
        juce::int64 expectedClose=0;if(closedUnixMs.compare_exchange_strong(expectedClose,juce::Time::getCurrentTime().toMilliseconds())){}
        active=false;stopping=true;if(signalConsumer)wake.signal();}
public:
    ~ProgrammeRecorder(){stop();}
    bool running()const{return active.load();}
    bool failed()const{return fault.load()!=0;}
    juce::int64 framesAccepted()const{return accepted.load();}
    juce::var report()const{const int code=fault.load();const char* why=code==1?"Recording queue overflow":code==2?"Recording write or flush failed":code==3?"Invalid programme samples":code==4?"Programme source interrupted; recording incomplete":"";
        return object({{"status",code?"FAIL":"PASS"},{"acceptedFrames",accepted.load()},{"writtenFrames",written.load()},{"droppedFrames",std::max(dropped.load(),accepted.load()-written.load())},{"error",why},{"sourceInterrupted",code==4},{"lossCountKnown",code!=4},
            {"firstDropMonotonicMs",firstDropMonoNs.load()/1000000.},{"lastDropMonotonicMs",lastDropMonoNs.load()/1000000.},
            {"firstDropUnixMs",firstDropUnixMs.load()},{"lastDropUnixMs",lastDropUnixMs.load()},
            {"maxDiskActivityGapMs",maxDiskGapMs.load()},{"lastWriteMonotonicMs",diskLastWriteMonoMs.load()/1000000.},
            {"queueReadyAtDrop",queueReadyAtDrop.load()},{"queueFreeAtDrop",queueFreeAtDrop.load()},
            {"openUnixMs",openUnixMs.load()},{"closedUnixMs",closedUnixMs.load()},
            {"lastWriteUnixMs",lastWriteUnixMs.load()},{"lastFrameContentUnixMs",lastFrameContentUnixMs.load()},
            {"writtenSeconds",frameRate.load()>0?written.load()/frameRate.load():0.},
            {"closedSeconds",closedUnixMs.load()>openUnixMs.load()?static_cast<double>(closedUnixMs.load()-openUnixMs.load())/1000.:0.}});}
    // A broken child/tap source can truncate a valid WAV without losing any
    // already accepted frames. Preserve them, but never report a complete take.
    void sourceFailed(){if(active.load())fail(4);}
    void start(const juce::File& file,double rate){if(file.exists())throw std::runtime_error("Recording destination already exists");if(!std::isfinite(rate)||rate<8000||rate>384000)throw std::runtime_error("Invalid recording sample rate");
        if(file.getParentDirectory().createDirectory().failed())throw std::runtime_error("Cannot create recording directory");
        std::unique_ptr<juce::OutputStream> stream=std::make_unique<juce::FileOutputStream>(file);if(!static_cast<juce::FileOutputStream*>(stream.get())->openedOk())throw std::runtime_error("Cannot open recording file");
        juce::WavAudioFormat format;auto writer=format.createWriterFor(stream,juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(2).withBitsPerSample(32));
        if(!writer)throw std::runtime_error("Cannot create stereo Float32 WAV writer");startWriter(std::move(writer));}
    void startWriter(std::unique_ptr<juce::AudioFormatWriter> writer){stop();if(!writer||writer->getNumChannels()!=2)throw std::runtime_error("Recording requires a stereo writer");
        samples.setSize(2,capacity);fifo.reset();accepted=0;written=0;dropped=0;firstDropMonoNs=0;lastDropMonoNs=0;firstDropUnixMs=0;lastDropUnixMs=0;maxDiskGapMs=0;diskLastWriteMonoMs=0;queueReadyAtDrop=0;queueFreeAtDrop=0;
        openUnixMs=juce::Time::getCurrentTime().toMilliseconds();closedUnixMs=0;lastWriteUnixMs=0;lastFrameContentUnixMs=openUnixMs.load();
        frameRate=writer->getSampleRate();fault=0;stopping=false;++epoch;active=true;
        try{disk=std::thread([this,writer=std::move(writer)]()mutable{juce::int64 flushed=0;auto lastActivity=juce::Time::getMillisecondCounterHiRes();try{
            while(!stopping||producers.load()!=0||fifo.getNumReady()>0){const auto activity=juce::Time::getMillisecondCounterHiRes();const auto gap=activity-lastActivity;lastActivity=activity;
                if(gap>maxDiskGapMs.load())maxDiskGapMs=static_cast<juce::int64>(gap);int a=0,n=0,b=0,m=0;fifo.prepareToRead(8192,a,n,b,m);
                if(!n&&!m){wake.wait(20);continue;}
                bool okay=true;for(const auto [offset,count]:std::array<std::pair<int,int>,2>{{{a,n},{b,m}}})if(count){const float* channels[]{samples.getReadPointer(0,offset),samples.getReadPointer(1,offset)};
                    if(!writer->writeFromFloatArrays(channels,2,count)){okay=false;break;}written+=count;}
                fifo.finishedRead(n+m);diskLastWriteMonoMs=static_cast<juce::int64>(juce::Time::getMillisecondCounterHiRes());
                lastWriteUnixMs=juce::Time::getCurrentTime().toMilliseconds();
                if(frameRate.load()>0)lastFrameContentUnixMs=openUnixMs.load()+static_cast<juce::int64>(written.load()*1000./frameRate.load());
                if(!okay){fail(2,fifo.getNumReady());break;}
                if(written.load()-flushed>=static_cast<juce::int64>(writer->getSampleRate())){if(!writer->flush()){fail(2,fifo.getNumReady());break;}flushed=written.load();}
            }
            if(!writer->flush())fail(2);
            }catch(...){fail(2);}
            writer.reset();active=false;
        });}catch(...){stop();throw;}}
    void push(const float* left,const float* right,int count,bool signalConsumer=true){if(count<=0)return;const auto generation=epoch.load();if(!active)return;++producers;
        struct Release {std::atomic<unsigned>& value;~Release(){--value;}} release{producers};
        if(!active||epoch.load()!=generation)return;
        if(count>capacity-1||fifo.getFreeSpace()<count){fail(1,count,signalConsumer);return;}
        for(int i=0;i<count;++i)if(!std::isfinite(left[i])||!std::isfinite(right[i])){fail(3,count,signalConsumer);return;}
        int a=0,n=0,b=0,m=0;fifo.prepareToWrite(count,a,n,b,m);
        if(n+m!=count){fail(1,count,signalConsumer);return;}
        for(int channel=0;channel<2;++channel){const auto* source=channel?right:left;if(n)juce::FloatVectorOperations::copy(samples.getWritePointer(channel,a),source,n);if(m)juce::FloatVectorOperations::copy(samples.getWritePointer(channel,b),source+n,m);}
        fifo.finishedWrite(count);accepted+=count;if(signalConsumer)wake.signal();}
    // Close sample admission now; draining/joining remains a disk-worker job.
    // A producer already admitted before this boundary may finish its block.
    void endInput(){active=false;++epoch;stopping=true;
        juce::int64 expectedClose=0;closedUnixMs.compare_exchange_strong(expectedClose,juce::Time::getCurrentTime().toMilliseconds());wake.signal();}
    void stop(){endInput();while(producers.load()!=0)std::this_thread::yield();if(disk.joinable())disk.join();samples.setSize(0,0);}
};
}
