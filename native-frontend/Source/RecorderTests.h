#pragma once
#include "ProgrammeRecorder.h"
namespace syzygy {
inline juce::var recorderTests(const juce::File& root){root.createDirectory();juce::Array<juce::var> rows;
    const auto require=[](bool value,const char* why){if(!value)throw std::runtime_error(why);};
    const auto check=[&](const char* name,const std::function<void()>& action){try{action();rows.add(object({{"case",name},{"status","PASS"}}));}catch(const std::exception& e){rows.add(object({{"case",name},{"status","FAIL"},{"error",e.what()}}));}};
    struct Stats{juce::int64 frames=0;bool ordered=true;};
    struct MemoryWriter:juce::AudioFormatWriter {std::shared_ptr<Stats> stats;bool reject=false,verify=false;
        MemoryWriter(std::shared_ptr<Stats> s,bool fail=false,bool order=false):AudioFormatWriter(nullptr,"Syzygy test",48000,2,32),stats(std::move(s)),reject(fail),verify(order){usesFloatingPointData=true;}
        bool write(const int** channels,int n)override{if(reject)return false;const auto* l=reinterpret_cast<const float*>(channels[0]);const auto* r=reinterpret_cast<const float*>(channels[1]);
            if(verify)for(int i=0;i<n;++i){const auto expected=static_cast<float>((stats->frames+i)%997)/997.f;stats->ordered&=l[i]==expected&&r[i]==-expected;}stats->frames+=n;return true;}
        bool flush()override{return !reject;}};
    check("Float32 WAV contains exact stereo samples",[&]{ProgrammeRecorder recorder;const auto file=root.getChildFile("samples.wav");recorder.start(file,48000);std::array<float,1000> l,r;for(size_t i=0;i<l.size();++i){l[i]=i==0?1.25f:static_cast<float>(i)/1000;r[i]=-.5f*l[i];}recorder.push(l.data(),r.data(),1000);recorder.stop();
        juce::WavAudioFormat format;std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(new juce::FileInputStream(file),true));require(reader&&reader->lengthInSamples==1000&&reader->numChannels==2&&reader->usesFloatingPointData,"WAV shape/format");juce::AudioBuffer<float> read(2,1000);require(reader->read(&read,0,1000,0,true,true),"Cannot decode recorded WAV");for(int i=0;i<1000;++i)require(read.getSample(0,i)==l[static_cast<size_t>(i)]&&read.getSample(1,i)==r[static_cast<size_t>(i)],"Recorded samples changed/clipped");require(recorder.report()["status"].toString()=="PASS"&&static_cast<juce::int64>(recorder.report()["writtenFrames"])==1000,"Recorder counters");});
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
    check("FIFO wrap preserves frame order",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();recorder.startWriter(std::make_unique<MemoryWriter>(stats,false,true));std::array<float,4096> l,r;
        for(int block=0;block<70;++block){for(int i=0;i<4096;++i){l[static_cast<size_t>(i)]=static_cast<float>((block*4096+i)%997)/997.f;r[static_cast<size_t>(i)]=-l[static_cast<size_t>(i)];}recorder.push(l.data(),r.data(),4096);juce::Thread::sleep(1);}recorder.stop();require(stats->ordered&&stats->frames==70*4096&&recorder.report()["status"].toString()=="PASS","FIFO wrap lost/reordered samples");});
    check("Queue overflow is explicit failure",[&]{
        ProgrammeRecorder recorder;
        recorder.startWriter(std::make_unique<MemoryWriter>(std::make_shared<Stats>()));
        const float sample=0;
        recorder.push(&sample,&sample,262144);
        recorder.push(&sample,&sample,1);
        recorder.stop();
        const auto report=recorder.report();
        require(report["status"].toString()=="FAIL"&&static_cast<juce::int64>(report["droppedFrames"])==262144,"Overflow reported success");
        require(report["takeIncomplete"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false)
                &&static_cast<juce::int64>(report["rejectedFrames"])==262144,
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
    bool pass=true;for(const auto& row:rows)pass&=row["status"].toString()=="PASS";return object({{"status",pass?"PASS":"FAIL"},{"audioDeviceOpened",false},{"rows",rows}});
}
}
