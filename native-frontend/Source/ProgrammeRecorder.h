#pragma once
#include "EngineFileHost.h"
#include "RecordingWaveHeader.h"
#include <array>
#include <juce_audio_formats/juce_audio_formats.h>
#include <atomic>
#include <thread>
#include <cmath>
#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <cerrno>
 #include <fcntl.h>
 #include <unistd.h>
#endif
namespace syzygy {
// One producer (native IPC reader), one disk consumer. The producer never waits
// for disk or locks the audio engine. Overflow is an explicit recording failure.
class ProgrammeRecorder {
    friend juce::var recorderTests(const juce::File&);

    // JUCE's WAV writer may return true from flush even if a header write
    // failed. Retain the stream outcome through the writer's last header rewrite.
    class CheckedWavOutput final : public juce::OutputStream {
    public:
        CheckedWavOutput(std::unique_ptr<juce::OutputStream> output, std::shared_ptr<bool> failure, int rate)
            : sink(std::move(output)), failed(std::move(failure)), sampleRate(rate) {}
        ~CheckedWavOutput() override {
            try {
                // JUCE rewrites the header before destroying this stream. It
                // promotes at 4 GiB of audio, but RIFF also counts the header.
                const auto payload = highWaterMark - recordingWave::headerBytes;
                if (!*failed && recordingWave::needsRf64(payload) && payload < (1LL << 32)) {
                    const auto header = recordingWave::header(sampleRate, payload, true);
                    if (setPosition(0))
                        write(header.getData(), header.getSize());
                }
                flush();
            } catch (...) {
                *failed = true;
            }
        }

        bool write(const void* data, size_t bytes) override {
            const auto ok = sink->write(data, bytes);
            *failed |= !ok;
            return ok;
        }
        bool setPosition(juce::int64 position) override {
            if (position == 0) highWaterMark = std::max(highWaterMark, sink->getPosition());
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
        const int sampleRate;
        juce::int64 highWaterMark = 0;
    };

    static constexpr int minimumQueueFrames=262144;
    static constexpr int queueSeconds=16;
    juce::AbstractFifo fifo{minimumQueueFrames};
    juce::AudioBuffer<float> samples;
    juce::WaitableEvent wake;
    std::thread disk;
    enum class Input { closed, prepared, accepting };
    std::atomic<Input> input{Input::closed};
    std::atomic<bool> stopping{false};
    std::atomic<unsigned> inputCalls{0};
    std::atomic<uint64_t> epoch{0};
    struct InputUse {
        std::atomic<unsigned>& count;
        explicit InputUse(std::atomic<unsigned>& active):count(active){++count;}
        ~InputUse(){--count;}
    };
    std::atomic<juce::int64> accepted{0},written{0},dropped{0},rejected{0};
    std::atomic<int> fault{0};
    void fail(int reason,juce::int64 count=0,bool signalConsumer=true){int expected=0;fault.compare_exchange_strong(expected,reason);dropped+=count;input=Input::closed;stopping=true;if(signalConsumer)wake.signal();}
    void rejectInput(int reason,int count,bool signalConsumer){
        rejected+=count;
        fail(reason,count,signalConsumer);
    }
    void failSourceIfCurrent(Input expected, uint64_t generation){
        // Keep stop/restart from finalizing this generation while a fault is
        // being reported. Closing input competes with a user's explicit stop.
        const InputUse use(inputCalls);
        if(epoch.load()!=generation||!input.compare_exchange_strong(expected,Input::closed))return;
        fail(4);
    }
    void failSource(Input expected){
        const auto generation=epoch.load();
        if(input.load()==expected)failSourceIfCurrent(expected,generation);
    }
public:
    ~ProgrammeRecorder(){stop();}
    enum class StartInput { immediate, deferred };
    bool running()const{return input.load()==Input::accepting;}
    bool beginInput(){
        auto expected=Input::prepared;
        return input.compare_exchange_strong(expected,Input::accepting);
    }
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
    void sourceFailed(){failSource(Input::accepting);}
    void sourceFailedBeforeInput(){failSource(Input::prepared);}
    void start(const juce::File& file,double rate,StartInput admission=StartInput::immediate){
        validateDestination(file.getParentDirectory(),rate);
        if(!startNewFile(file,rate,admission))throw std::runtime_error("Recording destination already exists");
    }
    juce::File startUnique(const juce::File& folder,const juce::String& stem,double rate,StartInput admission=StartInput::immediate){
        validateDestination(folder,rate);
        for(int attempt=0;attempt<100;++attempt){
            const auto file=folder.getNonexistentChildFile(stem,".wav");
            if(startNewFile(file,rate,admission))return file;
        }
        throw std::runtime_error("Cannot reserve a unique recording filename");
    }
    void startWriter(std::unique_ptr<juce::AudioFormatWriter> writer) {
        startWriterWithStatus(std::move(writer), {}, StartInput::immediate);
    }

private:
    static void validateDestination(const juce::File& folder,double rate){
        if(!std::isfinite(rate)||rate<8000||rate>384000)throw std::runtime_error("Invalid recording sample rate");
        if(folder.createDirectory().failed())throw std::runtime_error("Cannot create recording directory");
    }
    bool startNewFile(const juce::File& file,double rate,StartInput admission){
        // Reserve the filename across app instances before opening the JUCE
        // writer, which otherwise opens an existing file in append mode.
       #if JUCE_WINDOWS
        const auto handle=::CreateFileW(file.getFullPathName().toWideCharPointer(),GENERIC_WRITE,FILE_SHARE_READ,
                                        nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(handle==INVALID_HANDLE_VALUE){
            const auto error=::GetLastError();
            if(error==ERROR_FILE_EXISTS||error==ERROR_ALREADY_EXISTS)return false;
            throw std::runtime_error("Cannot create recording file");
        }
        ::CloseHandle(handle);
       #else
        const auto name=file.getFullPathName();
        const int handle=::open(name.toRawUTF8(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0666);
        if(handle<0){
            if(errno==EEXIST)return false;
            throw std::runtime_error("Cannot create recording file");
        }
        ::close(handle);
       #endif
        auto stream=std::make_unique<juce::FileOutputStream>(file,0);
        if(!stream->openedOk()||stream->getPosition()!=0)throw std::runtime_error("Cannot open an empty recording file");
        startWav(std::move(stream),rate,admission);
        return true;
    }
    void startWav(std::unique_ptr<juce::OutputStream> sink, double rate, StartInput admission=StartInput::immediate) {
        const auto failed = std::make_shared<bool>(false);
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<CheckedWavOutput>(std::move(sink), failed, static_cast<int>(rate));
        juce::WavAudioFormat format;
        auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions{}
            .withSampleRate(rate).withNumChannels(2).withBitsPerSample(32));
        if (!writer || *failed) throw std::runtime_error("Cannot write stereo Float32 WAV header");
        startWriterWithStatus(std::move(writer), failed, admission);
    }
    void startWriterWithStatus(std::unique_ptr<juce::AudioFormatWriter> writer, std::shared_ptr<bool> outputFailed, StartInput admission) {
        stop();
        if(!writer||writer->getNumChannels()!=2)throw std::runtime_error("Recording requires a stereo writer");
        const auto rate=writer->getSampleRate();
        if(!std::isfinite(rate)||rate<8000||rate>384000)throw std::runtime_error("Invalid recording sample rate");
        // Allocate and touch the buffer before opening sample admission.
        // AbstractFifo reserves one slot to distinguish full from empty.
        const auto slots=std::max(minimumQueueFrames,static_cast<int>(std::ceil(rate*queueSeconds))+1);
        samples.setSize(2,slots);
        samples.clear();
        fifo.setTotalSize(slots);
        accepted=0;written=0;dropped=0;rejected=0;fault=0;stopping=false;++epoch;
        input=admission==StartInput::deferred?Input::prepared:Input::accepting;
        try{disk=std::thread([this,writer=std::move(writer),outputFailed=std::move(outputFailed)]()mutable{juce::int64 flushed=0;try{
            while(!stopping||inputCalls.load()!=0||fifo.getNumReady()>0){int a=0,n=0,b=0,m=0;fifo.prepareToRead(8192,a,n,b,m);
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
            input=Input::closed;
        });}catch(...){stop();throw;}}
public:
    void push(const float* left,const float* right,int count,bool signalConsumer=true){if(count<=0)return;const auto generation=epoch.load();if(!running())return;
        const InputUse use(inputCalls);
        if(!running()||epoch.load()!=generation)return;
        if(fifo.getFreeSpace()<count){rejectInput(1,count,signalConsumer);return;}
        for(int i=0;i<count;++i)if(!std::isfinite(left[i])||!std::isfinite(right[i])){rejectInput(3,count,signalConsumer);return;}
        int a=0,n=0,b=0,m=0;fifo.prepareToWrite(count,a,n,b,m);
        if(n+m!=count){rejectInput(1,count,signalConsumer);return;}
        for(int channel=0;channel<2;++channel){const auto* source=channel?right:left;if(n)juce::FloatVectorOperations::copy(samples.getWritePointer(channel,a),source,n);if(m)juce::FloatVectorOperations::copy(samples.getWritePointer(channel,b),source+n,m);}
        fifo.finishedWrite(count);accepted+=count;if(signalConsumer)wake.signal();}
    // Close sample admission now; draining/joining remains a disk-worker job.
    // A producer already admitted before this boundary may finish its block.
    void endInput(){input=Input::closed;++epoch;stopping=true;wake.signal();}
    void stop(){endInput();while(inputCalls.load()!=0)std::this_thread::yield();if(disk.joinable())disk.join();samples.setSize(0,0);}
};
}
