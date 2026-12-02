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
    std::atomic<juce::int64> accepted{0},written{0},dropped{0},rejected{0};
    std::atomic<int> fault{0};
    // A false write/flush is not acknowledged; a partial extent may remain.
    void fail(int reason,juce::int64 count=0,bool signalConsumer=true){int expected=0;const bool first=fault.compare_exchange_strong(expected,reason);
        if(reason==1||reason==3){rejected+=count;dropped+=count;}
        else if(first)dropped+=count;
        if(!first)return;
        active=false;stopping=true;if(signalConsumer)wake.signal();}
    // Production push uses an empty hook that compiles away; the test entry can
    // pause after the active check to exercise fault/close races deterministically.
    template <typename Hook>
    void pushImpl(const float* left,const float* right,int count,bool signalConsumer,Hook&& hook){
        if(count<=0)return;const auto generation=epoch.load();if(!active)return;++producers;
        struct Release {std::atomic<unsigned>& value;~Release(){--value;}} release{producers};
        if(!active||epoch.load()!=generation)return;
        hook();
        if(count>capacity-1||fifo.getFreeSpace()<count){fail(1,count,signalConsumer);return;}
        for(int i=0;i<count;++i)if(!std::isfinite(left[i])||!std::isfinite(right[i])){fail(3,count,signalConsumer);return;}
        int a=0,n=0,b=0,m=0;fifo.prepareToWrite(count,a,n,b,m);
        if(n+m!=count){fail(1,count,signalConsumer);return;}
        for(int channel=0;channel<2;++channel){const auto* source=channel?right:left;if(n)juce::FloatVectorOperations::copy(samples.getWritePointer(channel,a),source,n);if(m)juce::FloatVectorOperations::copy(samples.getWritePointer(channel,b),source+n,m);}
        fifo.finishedWrite(count);accepted+=count;if(signalConsumer)wake.signal();}
    template <typename Hook>
    void pushForTest(const float* left,const float* right,int count,Hook&& hook){pushImpl(left,right,count,true,hook);}
    friend juce::var recorderTests(const juce::File& root);
public:
    ~ProgrammeRecorder(){stop();}
    bool running()const{return active.load();}
    bool failed()const{return fault.load()!=0;}
    juce::int64 framesAccepted()const{return accepted.load();}
    juce::var report()const{const int code=fault.load();const char* why=code==1?"Recording queue overflow":code==2?"Recording write or flush failed":code==3?"Invalid programme samples":code==4?"Programme source interrupted; recording incomplete":"";
        // droppedFrames is kept for existing readers: admission rejections plus
        // accepted-but-unwritten frames, whichever is larger. It is not total
        // take loss; frames offered after admission closes are not observed.
        // New readers use rejectedFrames, takeIncomplete and lossCountKnown.
        // writtenFrames counts only writer-acknowledged frames; a false write or
        // flush may leave a partial WAV extent and is not counted.
        return object({{"status",code?"FAIL":"PASS"},{"acceptedFrames",accepted.load()},{"writtenFrames",written.load()},
            {"rejectedFrames",rejected.load()},{"droppedFrames",std::max(dropped.load(),accepted.load()-written.load())},
            {"error",why},{"sourceInterrupted",code==4},{"takeIncomplete",code!=0},
            {"lossCountKnown",code==0}});}
    // A broken child/tap source can truncate a valid WAV without losing any
    // already accepted frames. Preserve them, but never report a complete take.
    void sourceFailed(){if(active.load())fail(4);}
    void start(const juce::File& file,double rate){if(file.exists())throw std::runtime_error("Recording destination already exists");if(!std::isfinite(rate)||rate<8000||rate>384000)throw std::runtime_error("Invalid recording sample rate");
        if(file.getParentDirectory().createDirectory().failed())throw std::runtime_error("Cannot create recording directory");
        std::unique_ptr<juce::OutputStream> stream=std::make_unique<juce::FileOutputStream>(file);if(!static_cast<juce::FileOutputStream*>(stream.get())->openedOk())throw std::runtime_error("Cannot open recording file");
        juce::WavAudioFormat format;auto writer=format.createWriterFor(stream,juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(2).withBitsPerSample(32));
        if(!writer)throw std::runtime_error("Cannot create stereo Float32 WAV writer");startWriter(std::move(writer));}
    void startWriter(std::unique_ptr<juce::AudioFormatWriter> writer){stop();if(!writer||writer->getNumChannels()!=2)throw std::runtime_error("Recording requires a stereo writer");
        samples.setSize(2,capacity);fifo.reset();accepted=0;written=0;dropped=0;rejected=0;fault=0;stopping=false;++epoch;active=true;
        try{disk=std::thread([this,writer=std::move(writer)]()mutable{juce::int64 flushed=0;try{
            while(!stopping||producers.load()!=0||fifo.getNumReady()>0){int a=0,n=0,b=0,m=0;fifo.prepareToRead(8192,a,n,b,m);
                if(!n&&!m){wake.wait(20);continue;}
                bool okay=true;for(const auto [offset,count]:std::array<std::pair<int,int>,2>{{{a,n},{b,m}}})if(count){const float* channels[]{samples.getReadPointer(0,offset),samples.getReadPointer(1,offset)};
                    if(!writer->writeFromFloatArrays(channels,2,count)){okay=false;break;}written+=count;}
                fifo.finishedRead(n+m);if(!okay){fail(2,fifo.getNumReady());break;}
                if(written.load()-flushed>=static_cast<juce::int64>(writer->getSampleRate())){if(!writer->flush()){fail(2,fifo.getNumReady());break;}flushed=written.load();}
            }
            if(!writer->flush())fail(2);
            }catch(...){fail(2);}
            writer.reset();active=false;
        });}catch(...){stop();throw;}}
    void push(const float* left,const float* right,int count,bool signalConsumer=true){pushImpl(left,right,count,signalConsumer,[]{});}
    // Close sample admission now; draining/joining remains a disk-worker job.
    // A producer already admitted before this boundary may finish its block.
    void endInput(){active=false;++epoch;stopping=true;wake.signal();}
    void stop(){endInput();while(producers.load()!=0)std::this_thread::yield();if(disk.joinable())disk.join();samples.setSize(0,0);}
};
}
