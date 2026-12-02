#pragma once
#include "ProgrammeRecorder.h"
#include <vector>
namespace syzygy {
inline juce::var recorderTests(const juce::File& root){root.createDirectory();juce::Array<juce::var> rows;
    const auto require=[](bool value,const char* why){if(!value)throw std::runtime_error(why);};
    juce::var detail;
    const auto check=[&](const char* name,const std::function<void()>& action){detail=juce::var{};try{action();auto row=object({{"case",name},{"status","PASS"}});if(!detail.isVoid())row.getDynamicObject()->setProperty("detail",detail);rows.add(row);}catch(const std::exception& e){auto row=object({{"case",name},{"status","FAIL"},{"error",e.what()}});if(!detail.isVoid())row.getDynamicObject()->setProperty("detail",detail);rows.add(row);}};
    struct Stats{juce::int64 frames=0;bool ordered=true;};
    struct MemoryWriter:juce::AudioFormatWriter {std::shared_ptr<Stats> stats;bool reject=false,verify=false;
        MemoryWriter(std::shared_ptr<Stats> s,bool fail=false,bool order=false):AudioFormatWriter(nullptr,"Syzygy test",48000,2,32),stats(std::move(s)),reject(fail),verify(order){usesFloatingPointData=true;}
        bool write(const int** channels,int n)override{if(reject)return false;const auto* l=reinterpret_cast<const float*>(channels[0]);const auto* r=reinterpret_cast<const float*>(channels[1]);
            if(verify)for(int i=0;i<n;++i){const auto expected=static_cast<float>((stats->frames+i)%997)/997.f;stats->ordered&=l[i]==expected&&r[i]==-expected;}stats->frames+=n;return true;}
        bool flush()override{return !reject;}};
    struct GateWriter:juce::AudioFormatWriter {std::shared_ptr<Stats> stats;std::shared_ptr<std::atomic<bool>> open;
        GateWriter(std::shared_ptr<Stats> s,std::shared_ptr<std::atomic<bool>> o):AudioFormatWriter(nullptr,"Syzygy gate",48000,2,32),stats(std::move(s)),open(std::move(o)){usesFloatingPointData=true;}
        bool write(const int**,int n)override{while(!open->load())juce::Thread::sleep(1);stats->frames+=n;return true;}
        bool flush()override{return true;}};
    struct FlushFailWriter:juce::AudioFormatWriter {std::shared_ptr<Stats> stats;
        FlushFailWriter(std::shared_ptr<Stats> s):AudioFormatWriter(nullptr,"Syzygy flush",48000,2,32),stats(std::move(s)){usesFloatingPointData=true;}
        bool write(const int**,int n)override{stats->frames+=n;return true;}
        bool flush()override{return false;}};
    struct GateFailWriter:juce::AudioFormatWriter {std::shared_ptr<Stats> stats;std::shared_ptr<std::atomic<bool>> release,entered;
        GateFailWriter(std::shared_ptr<Stats> s,std::shared_ptr<std::atomic<bool>> r,std::shared_ptr<std::atomic<bool>> e):AudioFormatWriter(nullptr,"Syzygy gate-fail",48000,2,32),stats(std::move(s)),release(std::move(r)),entered(std::move(e)){usesFloatingPointData=true;}
        bool write(const int**,int)override{*entered=true;while(!release->load())juce::Thread::sleep(1);return false;}
        bool flush()override{return true;}};
    struct PartialWriter:juce::AudioFormatWriter {std::shared_ptr<Stats> stats;
        PartialWriter(std::shared_ptr<Stats> s):AudioFormatWriter(nullptr,"Syzygy partial",48000,2,32),stats(std::move(s)){usesFloatingPointData=true;}
        bool write(const int**,int n)override{stats->frames+=n/2;return false;}
        bool flush()override{return true;}};
    struct RaceCleanup {
        std::shared_ptr<std::atomic<bool>> writerGate, admissionGate;
        std::thread* producer = nullptr;
        ~RaceCleanup() {
            if (writerGate) *writerGate = true;
            if (admissionGate) *admissionGate = false;
            if (producer && producer->joinable()) producer->join();
        }
    };
    const auto waitFor = [](const std::function<bool()>& ready, const char* why) {
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2000.;
        while (!ready()) {
            if (juce::Time::getMillisecondCounterHiRes() > deadline) throw std::runtime_error(why);
            juce::Thread::sleep(1);
        }
    };
    check("Float32 WAV contains exact stereo samples",[&]{ProgrammeRecorder recorder;const auto file=root.getChildFile("samples.wav");recorder.start(file,48000);std::array<float,1000> l,r;for(size_t i=0;i<l.size();++i){l[i]=i==0?1.25f:static_cast<float>(i)/1000;r[i]=-.5f*l[i];}recorder.push(l.data(),r.data(),1000);recorder.stop();
        juce::WavAudioFormat format;std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(new juce::FileInputStream(file),true));require(reader&&reader->lengthInSamples==1000&&reader->numChannels==2&&reader->usesFloatingPointData,"WAV shape/format");juce::AudioBuffer<float> read(2,1000);require(reader->read(&read,0,1000,0,true,true),"Cannot decode recorded WAV");for(int i=0;i<1000;++i)require(read.getSample(0,i)==l[static_cast<size_t>(i)]&&read.getSample(1,i)==r[static_cast<size_t>(i)],"Recorded samples changed/clipped");require(recorder.report()["status"].toString()=="PASS"&&static_cast<juce::int64>(recorder.report()["writtenFrames"])==1000,"Recorder counters");});
    check("Existing file is preserved",[&]{const auto file=root.getChildFile("existing.wav");file.replaceWithText("keep this file");ProgrammeRecorder recorder;bool rejected=false;try{recorder.start(file,48000);}catch(...){rejected=true;}require(rejected&&file.loadFileAsString()=="keep this file","Existing destination overwritten");});
    check("FIFO wrap preserves frame order",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();recorder.startWriter(std::make_unique<MemoryWriter>(stats,false,true));std::array<float,4096> l,r;
        for(int block=0;block<70;++block){for(int i=0;i<4096;++i){l[static_cast<size_t>(i)]=static_cast<float>((block*4096+i)%997)/997.f;r[static_cast<size_t>(i)]=-l[static_cast<size_t>(i)];}recorder.push(l.data(),r.data(),4096);juce::Thread::sleep(1);}recorder.stop();require(stats->ordered&&stats->frames==70*4096&&recorder.report()["status"].toString()=="PASS","FIFO wrap lost/reordered samples");});
    check("Queue overflow is explicit failure",[&]{ProgrammeRecorder recorder;recorder.startWriter(std::make_unique<MemoryWriter>(std::make_shared<Stats>()));const float sample=0;recorder.push(&sample,&sample,262144);recorder.stop();require(recorder.report()["status"].toString()=="FAIL"&&static_cast<juce::int64>(recorder.report()["droppedFrames"])==262144,"Overflow reported success");});
    check("Disk write/flush failure is explicit",[&]{ProgrammeRecorder recorder;recorder.startWriter(std::make_unique<MemoryWriter>(std::make_shared<Stats>(),true));std::array<float,64> data{};recorder.push(data.data(),data.data(),64);recorder.stop();const auto report=recorder.report();require(report["status"].toString()=="FAIL"&&static_cast<juce::int64>(report["droppedFrames"])==64,"Write failure lost diagnostics");});
    check("Nonfinite samples are rejected",[&]{ProgrammeRecorder recorder;recorder.startWriter(std::make_unique<MemoryWriter>(std::make_shared<Stats>()));std::array<float,8> data{};data[3]=std::numeric_limits<float>::quiet_NaN();recorder.push(data.data(),data.data(),8);recorder.stop();require(recorder.report()["status"].toString()=="FAIL"&&static_cast<juce::int64>(recorder.report()["writtenFrames"])==0,"NaN recorded");});
    check("Repeated start/stop joins disk workers",[&]{ProgrammeRecorder recorder;std::array<float,64> data{};for(int i=0;i<20;++i){auto stats=std::make_shared<Stats>();recorder.startWriter(std::make_unique<MemoryWriter>(stats));recorder.push(data.data(),data.data(),64);recorder.stop();require(!recorder.running()&&stats->frames==64,"Recorder thread remained active or lost frames");}});
    check("Source failure preserves frames and next take resets fault",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();std::array<float,64> data{};data.fill(.125f);
        recorder.startWriter(std::make_unique<MemoryWriter>(stats));recorder.push(data.data(),data.data(),64);recorder.sourceFailed();recorder.stop();const auto report=recorder.report();
        require(report["status"].toString()=="FAIL"&&report["sourceInterrupted"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false)&&stats->frames==64,"Interrupted source was successful or accepted frames lost");
        auto retry=std::make_shared<Stats>();recorder.startWriter(std::make_unique<MemoryWriter>(retry));recorder.push(data.data(),data.data(),64);recorder.stop();recorder.sourceFailed();
        require(recorder.report()["status"].toString()=="PASS"&&recorder.report()["sourceInterrupted"]==juce::var(false)&&retry->frames==64,"Old source failure poisoned next take or idle recorder");});
    check("End input freezes admission but drains accepted frames",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();std::array<float,64> data{};data.fill(.125f);
        recorder.startWriter(std::make_unique<MemoryWriter>(stats));recorder.push(data.data(),data.data(),64);recorder.endInput();recorder.endInput();recorder.push(data.data(),data.data(),64);recorder.sourceFailed();recorder.stop();
        const auto report=recorder.report();require(stats->frames==64&&static_cast<juce::int64>(report["acceptedFrames"])==64&&report["status"].toString()=="PASS"&&report["sourceInterrupted"]==juce::var(false),"Late input/source fault crossed requested stop boundary");
        auto next=std::make_shared<Stats>();recorder.startWriter(std::make_unique<MemoryWriter>(next));recorder.push(data.data(),data.data(),64);recorder.stop();require(next->frames==64&&recorder.report()["status"].toString()=="PASS","Next writer stayed closed");});
    check("Overflow reports exact observed rejection and unknown total loss",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();auto open=std::make_shared<std::atomic<bool>>(false);
        recorder.startWriter(std::make_unique<GateWriter>(stats,open));const std::array<float,480> block{};
        for(int i=0;i<2000&&!recorder.failed();++i)recorder.push(block.data(),block.data(),480);
        require(recorder.failed(),"FIFO did not overflow");*open=true;recorder.stop();const auto report=recorder.report();detail=report;
        const auto accepted=static_cast<juce::int64>(report["acceptedFrames"]);const auto written=static_cast<juce::int64>(report["writtenFrames"]);
        require(report["status"].toString()=="FAIL"&&report["takeIncomplete"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false),"Overflow take claim");
        require(static_cast<juce::int64>(report["rejectedFrames"])==480,"Rejected block not exact");
        require(accepted>0&&accepted==written,"Accepted/written not exact");
        require(static_cast<juce::int64>(report["droppedFrames"])==480,"Legacy droppedFrames changed");});
    check("Write failure reports exact accepted/written and unknown total loss",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();
        recorder.startWriter(std::make_unique<MemoryWriter>(stats,true));std::array<float,64> data{};recorder.push(data.data(),data.data(),64);
        const auto deadline=juce::Time::getMillisecondCounterHiRes()+2000.;while(!recorder.failed()&&juce::Time::getMillisecondCounterHiRes()<deadline)juce::Thread::sleep(1);
        require(recorder.failed(),"Write failure not observed");const auto report=recorder.report();detail=report;
        require(static_cast<juce::int64>(report["acceptedFrames"])==64&&static_cast<juce::int64>(report["writtenFrames"])==0&&static_cast<juce::int64>(report["rejectedFrames"])==0,"Write failure frame counts");
        require(report["takeIncomplete"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false),"Write failure take claim");
        recorder.stop();require(static_cast<juce::int64>(recorder.report()["droppedFrames"])==64,"Legacy droppedFrames lost the unwritten block");});
    check("Failed flush after stop leaves the readable extent uncertain",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();
        recorder.startWriter(std::make_unique<FlushFailWriter>(stats));std::array<float,64> data{};recorder.push(data.data(),data.data(),64);recorder.endInput();recorder.stop();const auto report=recorder.report();detail=report;
        require(report["status"].toString()=="FAIL"&&report["takeIncomplete"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false),"Flush take claim");
        require(static_cast<juce::int64>(report["acceptedFrames"])==64&&static_cast<juce::int64>(report["writtenFrames"])==64&&static_cast<juce::int64>(report["rejectedFrames"])==0,"Flush frame counts");
        require(static_cast<juce::int64>(report["droppedFrames"])==0,"Flush reported unobserved loss");});
    check("Source interruption reports incomplete take with unknown total loss",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();std::array<float,64> data{};
        recorder.startWriter(std::make_unique<MemoryWriter>(stats));recorder.push(data.data(),data.data(),64);recorder.sourceFailed();recorder.stop();const auto report=recorder.report();
        detail=report;require(report["status"].toString()=="FAIL"&&report["sourceInterrupted"]==juce::var(true)&&report["takeIncomplete"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false),"Interruption take claim");
        require(static_cast<juce::int64>(report["acceptedFrames"])==64&&static_cast<juce::int64>(report["writtenFrames"])==64&&static_cast<juce::int64>(report["rejectedFrames"])==0&&static_cast<juce::int64>(report["droppedFrames"])==0,"Interruption frame counts");});
    check("Normal stop reports a complete take with exact frames",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();std::array<float,64> data{};
        recorder.startWriter(std::make_unique<MemoryWriter>(stats));recorder.push(data.data(),data.data(),64);recorder.stop();const auto report=recorder.report();
        detail=report;require(report["status"].toString()=="PASS"&&report["takeIncomplete"]==juce::var(false)&&report["lossCountKnown"]==juce::var(true),"Normal take claim");
        require(static_cast<juce::int64>(report["acceptedFrames"])==64&&static_cast<juce::int64>(report["writtenFrames"])==64&&static_cast<juce::int64>(report["rejectedFrames"])==0&&static_cast<juce::int64>(report["droppedFrames"])==0,"Normal frame counts");});
    check("Close racing a write failure leaves total loss unknown",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();auto release=std::make_shared<std::atomic<bool>>(false);auto entered=std::make_shared<std::atomic<bool>>(false);RaceCleanup cleanup;cleanup.writerGate=release;
        recorder.startWriter(std::make_unique<GateFailWriter>(stats,release,entered));std::array<float,64> data{};recorder.push(data.data(),data.data(),64);
        waitFor([&]{return entered->load();},"Writer did not enter write (timeout)");recorder.endInput();*release=true;recorder.stop();const auto report=recorder.report();detail=report;
        require(report["status"].toString()=="FAIL"&&static_cast<juce::int64>(report["acceptedFrames"])==64&&static_cast<juce::int64>(report["writtenFrames"])==0&&static_cast<juce::int64>(report["rejectedFrames"])==0,"Close-race frame counts");
        require(report["takeIncomplete"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false)&&static_cast<juce::int64>(report["droppedFrames"])==64,"Close-race claimed exact loss");});
    check("Partial write is not acknowledged as written",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();
        recorder.startWriter(std::make_unique<PartialWriter>(stats));std::array<float,64> data{};recorder.push(data.data(),data.data(),64);recorder.stop();const auto report=recorder.report();detail=report;
        require(static_cast<juce::int64>(report["acceptedFrames"])==64&&static_cast<juce::int64>(report["writtenFrames"])==0&&static_cast<juce::int64>(report["rejectedFrames"])==0,"Partial write was acknowledged");
        require(report["takeIncomplete"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false)&&static_cast<juce::int64>(report["droppedFrames"])==64,"Partial write claimed exact loss");
        require(stats->frames==32,"Partial writer did not write its prefix");});
    check("Overlapping disk failure still counts an observed rejection",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();auto release=std::make_shared<std::atomic<bool>>(false);auto entered=std::make_shared<std::atomic<bool>>(false);
        auto admissionGate=std::make_shared<std::atomic<bool>>(false);auto admissionReached=std::make_shared<std::atomic<bool>>(false);std::vector<float> big(262144);std::thread producer;RaceCleanup cleanup;cleanup.writerGate=release;cleanup.admissionGate=admissionGate;cleanup.producer=&producer;
        recorder.startWriter(std::make_unique<GateFailWriter>(stats,release,entered));std::array<float,64> data{};recorder.push(data.data(),data.data(),64);
        waitFor([&]{return entered->load();},"Writer did not enter write (timeout)");
        producer=std::thread([&,admissionGate,admissionReached]{recorder.pushForTest(big.data(),big.data(),262144,[&]{admissionReached->store(true);while(admissionGate->load())juce::Thread::sleep(1);});});
        waitFor([&]{return admissionReached->load();},"Producer did not reach admission (timeout)");*release=true;
        waitFor([&]{return recorder.failed();},"Disk failure not observed (timeout)");admissionGate->store(false);producer.join();recorder.stop();const auto report=recorder.report();detail=report;
        require(static_cast<juce::int64>(report["acceptedFrames"])==64&&static_cast<juce::int64>(report["writtenFrames"])==0&&report["takeIncomplete"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false),"Overlap frame counts");
        require(static_cast<juce::int64>(report["rejectedFrames"])==262144&&static_cast<juce::int64>(report["droppedFrames"])==262144,"Overlap rejection was lost");});
    check("Invalid samples are counted as an observed rejection",[&]{ProgrammeRecorder recorder;auto stats=std::make_shared<Stats>();
        recorder.startWriter(std::make_unique<MemoryWriter>(stats));std::array<float,8> data{};data[3]=std::numeric_limits<float>::quiet_NaN();recorder.push(data.data(),data.data(),8);recorder.stop();const auto report=recorder.report();detail=report;
        require(report["status"].toString()=="FAIL"&&static_cast<juce::int64>(report["acceptedFrames"])==0&&static_cast<juce::int64>(report["writtenFrames"])==0&&static_cast<juce::int64>(report["rejectedFrames"])==8,"Invalid samples not counted");
        require(report["takeIncomplete"]==juce::var(true)&&report["lossCountKnown"]==juce::var(false)&&static_cast<juce::int64>(report["droppedFrames"])==8,"Invalid sample claim");});
    bool pass=true;for(const auto& row:rows)pass&=row["status"].toString()=="PASS";return object({{"status",pass?"PASS":"FAIL"},{"audioDeviceOpened",false},{"rows",rows}});
}
}
