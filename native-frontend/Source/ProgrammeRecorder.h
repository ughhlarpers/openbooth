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
    friend juce::var recorderTests(const juce::File&);

    // JUCE's WAV writer may return true from flush even if a header write
    // failed. Retain the stream outcome through the writer's last header rewrite.
    class CheckedWavOutput final : public juce::OutputStream {
    public:
        CheckedWavOutput(std::unique_ptr<juce::OutputStream> output, std::shared_ptr<bool> failure)
            : sink(std::move(output)), failed(std::move(failure)) {}
        ~CheckedWavOutput() override { flush(); }

        bool write(const void* data, size_t bytes) override {
            const auto ok = sink->write(data, bytes);
            *failed |= !ok;
            return ok;
        }
        bool setPosition(juce::int64 position) override {
            const auto ok = sink->setPosition(position);
            *failed |= !ok;
            return ok;
        }
        juce::int64 getPosition() override { return sink->getPosition(); }
        void flush() override {
            sink->flush();
            if (auto* file = dynamic_cast<juce::FileOutputStream*>(sink.get()))
                *failed |= file->getStatus().failed();
        }

    private:
        std::unique_ptr<juce::OutputStream> sink;
        std::shared_ptr<bool> failed;
    };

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
    void fail(int reason,juce::int64 count=0,bool signalConsumer=true){int expected=0;fault.compare_exchange_strong(expected,reason);dropped+=count;active=false;stopping=true;if(signalConsumer)wake.signal();}
    void rejectInput(int reason,int count,bool signalConsumer){
        rejected+=count;
        fail(reason,count,signalConsumer);
    }
public:
    ~ProgrammeRecorder(){stop();}
    bool running()const{return active.load();}
    bool failed()const{return fault.load()!=0;}
    juce::int64 framesAccepted()const{return accepted.load();}
    juce::var report()const{const int code=fault.load();const char* why=code==1?"Recording queue overflow":code==2?"Recording write or flush failed":code==3?"Invalid programme samples":code==4?"Programme source interrupted; recording incomplete":"";
        // Written frames were acknowledged by the writer. A failed write or
        // final flush can leave the readable extent uncertain. Legacy
        // droppedFrames does not include input after admission closed.
        const auto acceptedFrames=accepted.load(),writtenFrames=written.load();
        return object({{"status",code?"FAIL":"PASS"},{"acceptedFrames",acceptedFrames},{"writtenFrames",writtenFrames},
            {"rejectedFrames",rejected.load()},{"droppedFrames",std::max(dropped.load(),acceptedFrames-writtenFrames)},
            {"error",why},{"sourceInterrupted",code==4},{"takeIncomplete",code!=0},{"lossCountKnown",code==0}});}
    // A broken child/tap source can truncate a valid WAV without losing any
    // already accepted frames. Preserve them, but never report a complete take.
    void sourceFailed(){if(active.load())fail(4);}
    void start(const juce::File& file,double rate){if(file.exists())throw std::runtime_error("Recording destination already exists");if(!std::isfinite(rate)||rate<8000||rate>384000)throw std::runtime_error("Invalid recording sample rate");
        if(file.getParentDirectory().createDirectory().failed())throw std::runtime_error("Cannot create recording directory");
        auto stream=std::make_unique<juce::FileOutputStream>(file, 0);
        if(!stream->openedOk())throw std::runtime_error("Cannot open recording file");
        startWav(std::move(stream), rate);
    }
    void startWriter(std::unique_ptr<juce::AudioFormatWriter> writer) {
        startWriterWithStatus(std::move(writer), {});
    }

private:
    void startWav(std::unique_ptr<juce::OutputStream> sink, double rate) {
        const auto failed = std::make_shared<bool>(false);
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<CheckedWavOutput>(std::move(sink), failed);
        juce::WavAudioFormat format;
        auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions{}
            .withSampleRate(rate).withNumChannels(2).withBitsPerSample(32));
        if (!writer || *failed) throw std::runtime_error("Cannot write stereo Float32 WAV header");
        startWriterWithStatus(std::move(writer), failed);
    }
    void startWriterWithStatus(std::unique_ptr<juce::AudioFormatWriter> writer, std::shared_ptr<bool> outputFailed) {
        stop();
        if(!writer||writer->getNumChannels()!=2)throw std::runtime_error("Recording requires a stereo writer");
        samples.setSize(2,capacity);fifo.reset();accepted=0;written=0;dropped=0;rejected=0;fault=0;stopping=false;++epoch;active=true;
        try{disk=std::thread([this,writer=std::move(writer),outputFailed=std::move(outputFailed)]()mutable{juce::int64 flushed=0;try{
            while(!stopping||producers.load()!=0||fifo.getNumReady()>0){int a=0,n=0,b=0,m=0;fifo.prepareToRead(8192,a,n,b,m);
                if(!n&&!m){wake.wait(20);continue;}
                bool okay=true;for(const auto [offset,count]:std::array<std::pair<int,int>,2>{{{a,n},{b,m}}})if(count){const float* channels[]{samples.getReadPointer(0,offset),samples.getReadPointer(1,offset)};
                    if(!writer->writeFromFloatArrays(channels,2,count)){okay=false;break;}written+=count;}
                fifo.finishedRead(n+m);if(!okay){fail(2,fifo.getNumReady());break;}
                if(written.load()-flushed>=static_cast<juce::int64>(writer->getSampleRate())){if(!writer->flush()||(outputFailed&&*outputFailed)){fail(2,fifo.getNumReady());break;}flushed=written.load();}
            }
            if(!writer->flush())fail(2);
            }catch(...){fail(2);}
            writer.reset();
            if(outputFailed&&*outputFailed)fail(2);
            active=false;
        });}catch(...){stop();throw;}}
public:
    void push(const float* left,const float* right,int count,bool signalConsumer=true){if(count<=0)return;const auto generation=epoch.load();if(!active)return;++producers;
        struct Release {std::atomic<unsigned>& value;~Release(){--value;}} release{producers};
        if(!active||epoch.load()!=generation)return;
        if(count>capacity-1||fifo.getFreeSpace()<count){rejectInput(1,count,signalConsumer);return;}
        for(int i=0;i<count;++i)if(!std::isfinite(left[i])||!std::isfinite(right[i])){rejectInput(3,count,signalConsumer);return;}
        int a=0,n=0,b=0,m=0;fifo.prepareToWrite(count,a,n,b,m);
        if(n+m!=count){rejectInput(1,count,signalConsumer);return;}
        for(int channel=0;channel<2;++channel){const auto* source=channel?right:left;if(n)juce::FloatVectorOperations::copy(samples.getWritePointer(channel,a),source,n);if(m)juce::FloatVectorOperations::copy(samples.getWritePointer(channel,b),source+n,m);}
        fifo.finishedWrite(count);accepted+=count;if(signalConsumer)wake.signal();}
    // Close sample admission now; draining/joining remains a disk-worker job.
    // A producer already admitted before this boundary may finish its block.
    void endInput(){active=false;++epoch;stopping=true;wake.signal();}
    void stop(){endInput();while(producers.load()!=0)std::this_thread::yield();if(disk.joinable())disk.join();samples.setSize(0,0);}
};
}
