#include "SharedAnalysis.h"
#include "SessionTests.h"
namespace syzygy {
juce::var sharedAnalysisTests(){
    SharedAnalysis a;a.identity=juce::String::repeatedString("a",64);a.frames=480000;a.sampleRate=24000;a.channels=2;a.bpm=120;a.origin=.125;a.title="Prepared track";a.artist="Artist";a.key="6A";a.prepared=true;a.bands={1,2,3,10,20,30};a.rgb={0x12,0x34,0x56,0x78};
    a.hotCues=juce::Array<juce::var>{object({{"hotCue",1},{"timeSec",1.25},{"loopTimeSec",3.25},{"comment","Intro"},{"color",object({{"r",12},{"g",34},{"b",56}})}})};
    juce::Array<juce::var> rows;const auto require=[](bool ok){if(!ok)throw std::runtime_error("Shared analysis contract failed");};
    const auto run=[&](const char* name,const std::function<void()>& test){try{test();rows.add(object({{"case",name},{"status","PASS"}}));}catch(const std::exception& e){rows.add(object({{"case",name},{"status","FAIL"},{"error",juce::String(e.what())}}));}};
    const auto reject=[&](juce::var value){bool rejected=false;try{SharedAnalysis::parse(value,a.identity);}catch(...){rejected=true;}require(rejected);};
    run("Round-trip retains exact grid, cues, labels, colors and waveform bytes",[&]{auto b=SharedAnalysis::parse(a.record(),a.identity);require(b.frames==a.frames&&b.sampleRate==a.sampleRate&&b.channels==2&&b.bands==a.bands&&b.rgb==a.rgb&&b.bpm==120&&b.origin==.125&&b.key=="6A"&&b.prepared&&b.hotCues[0]["comment"].toString()=="Intro"&&static_cast<int>(b.hotCues[0]["color"]["g"])==34);});
    run("Variable grids preserve timing while rejecting non-increasing beats",[&]{auto b=a;b.variable=true;b.beats={.125,.625,1.13,1.64};auto parsed=SharedAnalysis::parse(b.record(),a.identity);require(parsed.beats==b.beats);b.beats[2]=.625;reject(b.record());});
    run("Audio identity and supported schema are mandatory",[&]{auto v=a.record();v.getDynamicObject()->setProperty("identity",juce::String::repeatedString("b",64));reject(v);v=a.record();v.getDynamicObject()->setProperty("version",2);reject(v);});
    run("Decoded dimensions must match analysis exactly",[&]{a.validateAudio(480000,24000,2);for(int c=0;c<3;++c){bool failed=false;try{a.validateAudio(c==0?479999:480000,c==1?48000:24000,c==2?1:2);}catch(...){failed=true;}require(failed);}});
    run("Invalid BPM, nonfinite positions and waveform geometry cannot enter decks",[&]{auto b=a;b.bpm=std::numeric_limits<double>::quiet_NaN();reject(b.record());b=a;b.origin=std::numeric_limits<double>::infinity();reject(b.record());b=a;b.bands.push_back(1);reject(b.record());b=a;b.rgb.push_back(1);reject(b.record());});
    run("Unavailable BPM is explicit and does not require local reanalysis",[&]{auto b=a;b.bpm=0;b.prepared=false;b.bands.clear();b.rgb.clear();const auto parsed=SharedAnalysis::parse(b.record(),a.identity);require(parsed.bpm==0&&!parsed.prepared&&parsed.bands.empty());});
    run("Out-of-track and duplicate cues are rejected",[&]{auto v=a.record();v["hotCues"].getArray()->getReference(0).getDynamicObject()->setProperty("timeSec",21.);reject(v);v=a.record();v["hotCues"].getArray()->add((*v["hotCues"].getArray())[0].clone());reject(v);});
    bool pass=true;for(const auto& row:rows)pass&=row["status"].toString()=="PASS";return object({{"status",pass?"PASS":"FAIL"},{"rows",rows},{"audioDeviceOpened",false}});
}
}
