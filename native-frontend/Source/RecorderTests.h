#pragma once
#include "ProgrammeRecorder.h"
#include <barrier>
namespace syzygy {
inline juce::var recorderTests(const juce::File& root){root.createDirectory();juce::Array<juce::var> rows;
    const auto require=[](bool value,const char* why){if(!value)throw std::runtime_error(why);};
    const auto check=[&](const char* name,const std::function<void()>& action){try{action();rows.add(object({{"case",name},{"status","PASS"}}));}catch(const std::exception& e){rows.add(object({{"case",name},{"status","FAIL"},{"error",e.what()}}));}};
    struct Stats{juce::int64 frames=0;bool ordered=true;};
    struct MemoryWriter:juce::AudioFormatWriter {std::shared_ptr<Stats> stats;bool reject=false,verify=false;
        MemoryWriter(std::shared_ptr<Stats> s,bool fail=false,bool order=false,double rate=48000):AudioFormatWriter(nullptr,"OpenBooth test",rate,2,32),stats(std::move(s)),reject(fail),verify(order){usesFloatingPointData=true;}
        bool write(const int** channels,int n)override{if(reject)return false;const auto* l=reinterpret_cast<const float*>(channels[0]);const auto* r=reinterpret_cast<const float*>(channels[1]);
            if(verify)for(int i=0;i<n;++i){const auto expected=static_cast<float>((stats->frames+i)%997)/997.f;stats->ordered&=l[i]==expected&&r[i]==-expected;}stats->frames+=n;return true;}
        bool flush()override{return !reject;}};
    check("Float32 WAV contains exact stereo samples",[&]{ProgrammeRecorder recorder;const auto file=root.getChildFile("samples.wav");recorder.start(file,48000);std::array<float,1000> l,r;for(size_t i=0;i<l.size();++i){l[i]=i==0?1.25f:static_cast<float>(i)/1000;r[i]=-.5f*l[i];}recorder.push(l.data(),r.data(),1000);recorder.stop();
        juce::WavAudioFormat format;std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(new juce::FileInputStream(file),true));require(reader&&reader->lengthInSamples==1000&&reader->numChannels==2&&reader->usesFloatingPointData,"WAV shape/format");juce::AudioBuffer<float> read(2,1000);require(reader->read(&read,0,1000,0,true,true),"Cannot decode recorded WAV");for(int i=0;i<1000;++i)require(read.getSample(0,i)==l[static_cast<size_t>(i)]&&read.getSample(1,i)==r[static_cast<size_t>(i)],"Recorded samples changed/clipped");require(recorder.report()["status"].toString()=="PASS"&&static_cast<juce::int64>(recorder.report()["writtenFrames"])==1000,"Recorder counters");});
    check("WAV finalization before the 4 GiB payload boundary uses RF64",[&]{
        constexpr juce::int64 headerSize = 104;
        constexpr juce::int64 payload = (1LL << 32) - (headerSize - 8);
        struct HeaderCapture final : juce::OutputStream {
            explicit HeaderCapture(std::array<uint8_t, headerSize>& result) : header(result) {}
            bool write(const void* data, size_t size) override {
                if (position < headerSize)
                    std::memcpy(header.data() + position, data,
                                std::min(size, static_cast<size_t>(headerSize - position)));
                position += static_cast<juce::int64>(size);
                return true;
            }
            bool setPosition(juce::int64 next) override { position = next; return true; }
            juce::int64 getPosition() override { return position; }
            void flush() override {}
            std::array<uint8_t, headerSize>& header;
            juce::int64 position = 0;
        };

        std::array<uint8_t, headerSize> header{};
        auto failed = std::make_shared<bool>(false);
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<ProgrammeRecorder::CheckedWavOutput>(
            std::make_unique<HeaderCapture>(header), failed, 48000);
        juce::WavAudioFormat format;
        auto writer = format.createWriterFor(stream, juce::AudioFormatWriterOptions{}
            .withSampleRate(48000).withNumChannels(2).withBitsPerSample(32));
        require(writer != nullptr, "Cannot create the WAV writer");
        constexpr int blockSize = 1 << 20;
        juce::AudioBuffer<float> block(2, blockSize);
        block.clear();
        for (auto remaining = payload / 8; remaining > 0;) {
            const auto frames = static_cast<int>(std::min<juce::int64>(remaining, blockSize));
            require(writer->writeFromFloatArrays(block.getArrayOfReadPointers(), 2, frames),
                    "Cannot write virtual WAV samples");
            remaining -= frames;
        }
        require(writer->flush(), "Cannot flush virtual WAV");
        writer.reset();
        require(!*failed, "Virtual WAV stream failed");
        if (std::memcmp(header.data(), "RF64", 4) != 0)
            throw std::runtime_error("Expected RF64, found " + std::string(reinterpret_cast<char*>(header.data()), 4)
                + " with RIFF length " + std::to_string(juce::ByteOrder::littleEndianInt(header.data() + 4)));
        juce::MemoryInputStream sizes(header.data() + 20, 16, false);
        require(std::memcmp(header.data() + 12, "ds64", 4) == 0
                && sizes.readInt64() == payload + headerSize - 8 && sizes.readInt64() == payload
                && std::memcmp(header.data() + 96, "data", 4) == 0,
                "Incorrect RF64 sizes or audio offset");
    });
    struct HeaderFaultStream final : juce::OutputStream {
        explicit HeaderFaultStream(int firstFailedHeader) : failAt(firstFailedHeader) {}
        bool write(const void* data, size_t bytes) override {
            if (getPosition() == 0 && ++headers >= failAt) return false;
            return sink.write(data, bytes);
        }
        bool setPosition(juce::int64 pos) override { return sink.setPosition(pos); }
        juce::int64 getPosition() override { return sink.getPosition(); }
        void flush() override {}
        juce::MemoryOutputStream sink;
        const int failAt;
        int headers = 0;
    };
    check("Initial WAV header failure refuses recording",[&]{
        ProgrammeRecorder recorder;
        bool refused = false;
        try { recorder.startWav(std::make_unique<HeaderFaultStream>(1), 48000); }
        catch (const std::runtime_error&) { refused = true; }
        require(refused && !recorder.running(), "Failed initial header admitted a take");
    });
    for (const int failedHeader : {2, 3}) {
        check(failedHeader == 2 ? "Final WAV flush header failure fails take"
                                : "WAV writer destructor header failure fails take",[&]{
            ProgrammeRecorder recorder;
            recorder.startWav(std::make_unique<HeaderFaultStream>(failedHeader), 48000);
            std::array<float,64> data{};
            recorder.push(data.data(), data.data(), static_cast<int>(data.size()));
            recorder.stop();
            const auto report = recorder.report();
            require(report["status"].toString() == "FAIL"
                    && report["error"].toString() == "Recording write or flush failed"
                    && static_cast<juce::int64>(report["writtenFrames"]) == 64,
                    "Failed final header reported a successful take");
            require(report["takeIncomplete"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false)
                    &&static_cast<juce::int64>(report["rejectedFrames"])==0,
                    "A failed WAV finalization cannot establish total take loss");
        });
    }
    check("Existing file is preserved",[&]{const auto file=root.getChildFile("existing.wav");file.replaceWithText("keep this file");ProgrammeRecorder recorder;bool rejected=false;try{recorder.start(file,48000);}catch(...){rejected=true;}require(rejected&&file.loadFileAsString()=="keep this file","Existing destination overwritten");});
    struct TakeAttempt{juce::File file;juce::String error;};
    const auto simultaneousTakes=[&](const auto& openTake){
        std::array<TakeAttempt,2> attempts;
        std::barrier start(2);
        const auto record=[&](size_t index){
            start.arrive_and_wait();
            try{
                ProgrammeRecorder recorder;
                attempts[index].file=openTake(recorder);
                const float left=static_cast<float>(index+1)*.125f,right=-left;
                recorder.push(&left,&right,1);
                recorder.stop();
                require(!recorder.failed(),"Concurrent WAV write failed");
            }catch(const std::exception& e){attempts[index].error=e.what();}
        };
        std::jthread other([&]{record(0);});
        record(1);
        other.join();
        return attempts;
    };
    const auto checkTake=[&](const juce::File& file,size_t index){
        juce::WavAudioFormat format;
        std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(new juce::FileInputStream(file),true));
        require(reader&&reader->lengthInSamples==1&&reader->numChannels==2,"Concurrent take is not a one-frame stereo WAV");
        juce::AudioBuffer<float> samples(2,1);
        const float expected=static_cast<float>(index+1)*.125f;
        require(reader->read(&samples,0,1,0,true,true)&&samples.getSample(0,0)==expected
                &&samples.getSample(1,0)==-expected,"Concurrent take contains another recorder's samples");
    };
    check("Simultaneous automatic names preserve both takes",[&]{
        const auto existing=root.getChildFile("same-second.wav");
        require(existing.replaceWithText("keep the earlier take"),"Cannot create collision fixture");
        const auto takes=simultaneousTakes([&](ProgrammeRecorder& recorder){return recorder.startUnique(root,"same-second",48000);});
        require(takes[0].file!=takes[1].file&&existing.loadFileAsString()=="keep the earlier take","Automatic takes reused an existing destination");
        for(size_t i=0;i<takes.size();++i){
            require(takes[i].error.isEmpty()&&takes[i].file!=existing,"Automatic recording did not open its own destination");
            checkTake(takes[i].file,i);
        }
    });
    check("Simultaneous explicit paths admit exactly one take",[&]{
        const auto file=root.getChildFile("same-explicit-path.wav");
        const auto takes=simultaneousTakes([&](ProgrammeRecorder& recorder){recorder.start(file,48000);return file;});
        require(takes[0].error.isEmpty()!=takes[1].error.isEmpty(),"Explicit destination was not reserved once");
        const auto winner=takes[0].error.isEmpty()?size_t{0}:size_t{1};
        require(takes[1-winner].error=="Recording destination already exists","Collision did not report an existing file");
        checkTake(file,winner);
    });
    check("FIFO wrap preserves frame order",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();recorder.startWriter(std::make_unique<MemoryWriter>(stats,false,true));std::array<float,4096> l,r;
        const auto blocks=recorder.fifo.getTotalSize()/4096+5;
        for(int block=0;block<blocks;++block){for(int i=0;i<4096;++i){l[static_cast<size_t>(i)]=static_cast<float>((block*4096+i)%997)/997.f;r[static_cast<size_t>(i)]=-l[static_cast<size_t>(i)];}recorder.push(l.data(),r.data(),4096);juce::Thread::sleep(1);}recorder.stop();require(stats->ordered&&stats->frames==blocks*4096&&recorder.report()["status"].toString()=="PASS","FIFO wrap lost/reordered samples");});
    for (const int rate : {48000, 96000}) {
        check(rate == 48000 ? "48 kHz retains programme through a thirteen-second writer backlog"
                            : "96 kHz retains programme through a thirteen-second writer backlog", [&] {
            struct Gate { juce::WaitableEvent entered, release; };
            struct HeldWriter final : MemoryWriter {
                HeldWriter(std::shared_ptr<Stats> stats, Gate& g, int rate)
                    : MemoryWriter(std::move(stats), false, true, rate), gate(g) {}
                bool write(const int** channels, int frames) override {
                    if (!entered) {
                        entered = true;
                        gate.entered.signal();
                        if (!gate.release.wait(5000)) return false;
                    }
                    return MemoryWriter::write(channels, frames);
                }
                Gate& gate;
                bool entered = false;
            };
            Gate gate;
            ProgrammeRecorder recorder;
            struct Unlock {
                Gate& gate;
                ~Unlock() { gate.release.signal(); }
            } unlock{gate};
            auto stats = std::make_shared<Stats>();
            recorder.startWriter(std::make_unique<HeldWriter>(stats, gate, rate));
            std::array<float, 480> left, right;
            const auto push = [&](int first) {
                for (size_t i = 0; i < left.size(); ++i) {
                    left[i] = static_cast<float>((first + i) % 997) / 997.f;
                    right[i] = -left[i];
                }
                recorder.push(left.data(), right.data(), static_cast<int>(left.size()), first == 0);
            };
            push(0);
            require(gate.entered.wait(2000), "Recorder writer never entered held write");
            const auto frames = 13 * rate;
            for (int first = static_cast<int>(left.size()); first < frames; first += static_cast<int>(left.size()))
                push(first);
            require(recorder.framesAccepted() == frames && !recorder.failed(),
                    "Writer backlog rejected programme before thirteen seconds");
            gate.release.signal();
            recorder.stop();
            const auto report = recorder.report();
            require(report["status"].toString() == "PASS" && stats->ordered && stats->frames == frames
                    && static_cast<juce::int64>(report["rejectedFrames"]) == 0,
                    "Drained recording lost or reordered buffered frames");
            require(recorder.samples.getNumSamples() == 0, "Idle recorder retained its sample buffer");
        });
    }
    check("Queue overflow is explicit failure",[&]{
        ProgrammeRecorder recorder;
        recorder.startWriter(std::make_unique<MemoryWriter>(std::make_shared<Stats>()));
        const auto oversizedBlock=recorder.fifo.getTotalSize();
        const float sample=0;
        recorder.push(&sample,&sample,oversizedBlock);
        recorder.push(&sample,&sample,1);
        recorder.stop();
        const auto report=recorder.report();
        require(report["status"].toString()=="FAIL"&&static_cast<juce::int64>(report["droppedFrames"])==oversizedBlock,"Overflow reported success");
        require(report["takeIncomplete"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false)
                &&static_cast<juce::int64>(report["rejectedFrames"])==oversizedBlock,
                "The rejected block is observable but later missing frames are unknown");
    });
    check("Disk write/flush failure is explicit",[&]{
        ProgrammeRecorder recorder;
        recorder.startWriter(std::make_unique<MemoryWriter>(std::make_shared<Stats>(),true));
        std::array<float,64> data{};
        recorder.push(data.data(),data.data(),64);
        recorder.stop();
        const auto report=recorder.report();
        require(report["status"].toString()=="FAIL"&&static_cast<juce::int64>(report["droppedFrames"])==64,"Write failure lost diagnostics");
        require(report["lossCountKnown"]==juce::var(false)&&report["takeIncomplete"]==juce::var(true)
                &&static_cast<juce::int64>(report["rejectedFrames"])==0
                &&static_cast<juce::int64>(report["acceptedFrames"])==64
                &&static_cast<juce::int64>(report["writtenFrames"])==0,"Write failure conflated input rejection with unwritten frames");
    });
    check("Nonfinite samples are rejected",[&]{
        ProgrammeRecorder recorder;
        recorder.startWriter(std::make_unique<MemoryWriter>(std::make_shared<Stats>()));
        std::array<float,8> data{};
        data[3]=std::numeric_limits<float>::quiet_NaN();
        recorder.push(data.data(),data.data(),8);
        recorder.stop();
        const auto report=recorder.report();
        require(report["status"].toString()=="FAIL"&&static_cast<juce::int64>(report["writtenFrames"])==0,"NaN recorded");
        require(report["lossCountKnown"]==juce::var(false)&&static_cast<juce::int64>(report["rejectedFrames"])==8,
                "Invalid input rejection was not isolated");
    });
    check("Repeated start/stop joins disk workers",[&]{ProgrammeRecorder recorder;std::array<float,64> data{};for(int i=0;i<20;++i){auto stats=std::make_shared<Stats>();recorder.startWriter(std::make_unique<MemoryWriter>(stats));recorder.push(data.data(),data.data(),64);recorder.stop();require(!recorder.running()&&stats->frames==64,"Recorder thread remained active or lost frames");}});
    check("Source failure preserves frames and next take resets fault",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();std::array<float,64> data{};data.fill(.125f);
        recorder.startWriter(std::make_unique<MemoryWriter>(stats));recorder.push(data.data(),data.data(),64);recorder.sourceFailed();recorder.stop();const auto report=recorder.report();
        require(report["status"].toString()=="FAIL"&&report["sourceInterrupted"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false)&&stats->frames==64,"Interrupted source was successful or accepted frames lost");
        auto retry=std::make_shared<Stats>();recorder.startWriter(std::make_unique<MemoryWriter>(retry));recorder.push(data.data(),data.data(),64);recorder.stop();recorder.sourceFailed();
        const auto recovered=recorder.report();
        require(recovered["status"].toString()=="PASS"&&recovered["sourceInterrupted"]==juce::var(false)&&retry->frames==64,"Old source failure poisoned next take or idle recorder");
        require(recovered["takeIncomplete"]==juce::var(false)&&recovered["lossCountKnown"]==juce::var(true)
                &&static_cast<juce::int64>(recovered["rejectedFrames"])==0,"Complete take retained loss or rejection status");});
    check("End input freezes admission but drains accepted frames",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();std::array<float,64> data{};data.fill(.125f);
        recorder.startWriter(std::make_unique<MemoryWriter>(stats));recorder.push(data.data(),data.data(),64);recorder.endInput();recorder.endInput();recorder.push(data.data(),data.data(),64);recorder.sourceFailed();recorder.stop();
        const auto report=recorder.report();require(stats->frames==64&&static_cast<juce::int64>(report["acceptedFrames"])==64&&report["status"].toString()=="PASS"&&report["sourceInterrupted"]==juce::var(false),"Late input/source fault crossed requested stop boundary");
        auto next=std::make_shared<Stats>();recorder.startWriter(std::make_unique<MemoryWriter>(next));recorder.push(data.data(),data.data(),64);recorder.stop();require(next->frames==64&&recorder.report()["status"].toString()=="PASS","Next writer stayed closed");});
    check("A delayed source fault cannot mark a manually stopped take incomplete",[&]{
        ProgrammeRecorder recorder;
        auto stats=std::make_shared<Stats>();
        std::array<float,64> data{};
        recorder.startWriter(std::make_unique<MemoryWriter>(stats));
        recorder.push(data.data(),data.data(),64);
        const auto interruptedGeneration=recorder.epoch.load();
        recorder.endInput();
        recorder.failSourceIfCurrent(ProgrammeRecorder::Input::accepting,interruptedGeneration);
        recorder.stop();
        require(stats->frames==64&&recorder.report()["status"].toString()=="PASS"
                &&recorder.report()["sourceInterrupted"]==juce::var(false),
                "A stale interruption changed the result after manual stop");
    });
    check("An interruption observed on an earlier take cannot close its replacement",[&]{
        ProgrammeRecorder recorder;
        std::array<float,64> data{};
        recorder.startWriter(std::make_unique<MemoryWriter>(std::make_shared<Stats>()));
        const auto interruptedGeneration=recorder.epoch.load();
        recorder.stop();
        auto next=std::make_shared<Stats>();
        recorder.startWriter(std::make_unique<MemoryWriter>(next));
        recorder.failSourceIfCurrent(ProgrammeRecorder::Input::accepting,interruptedGeneration);
        recorder.push(data.data(),data.data(),64);
        recorder.stop();
        require(next->frames==64&&recorder.report()["status"].toString()=="PASS",
                "A stale interruption closed the replacement recorder");
    });
    bool pass=true;for(const auto& row:rows)pass&=row["status"].toString()=="PASS";return object({{"status",pass?"PASS":"FAIL"},{"audioDeviceOpened",false},{"rows",rows}});
}
}
