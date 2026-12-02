#include "SessionTests.h"
#include <iostream>
#include "DiagnosticsStats.h"
int main(int argc,char** argv){
    using namespace juce;StringArray args;for(int i=1;i<argc;++i)args.add(String::fromUTF8(argv[i]));
    try{if(args.size()==2&&args[0]=="--grid-jump-tests"){const auto result=syzygy::gridJumpTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}if(args.size()==2&&args[0]=="--launch-quantization-tests"){const auto result=syzygy::launchQuantizationTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}if(args.size()==2&&args[0]=="--queue-retirement-tests"){const auto result=syzygy::queueRetirementTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}if(args.size()==2&&args[0]=="--diagnostic-stats-tests"){
        const auto require=[](bool yes){if(!yes)throw std::runtime_error("Diagnostic statistic contract failed");};
        syzygy::RecentNumbers r;require(r.report()["p50"].isVoid());r.add(-1);r.add(std::numeric_limits<double>::infinity());require(r.total==0);
        for(int i=1;i<=256;++i)r.add(i);auto v=r.report();require(static_cast<int>(v["recentCount"])==128&&static_cast<int>(v["count"])==256&&static_cast<double>(v["maximum"])==256&&static_cast<double>(v["p50"])==192);
        r.clear();require(r.total==0&&r.report()["maximum"].isVoid());
        syzygy::WavePaintStats w;w.reset(true);w.mode(0,true,true,1000);for(int i=0;i<60;++i)w.painted(0,1000+i*1000./60,1000+i*1000./60+.25);v=w.report(2000)["decks"][0];require(std::abs(static_cast<double>(v["paintsPerSecond"])-60)<.01);
        require(std::abs(static_cast<double>(v["paintCallbackDurationMs"]["p95"])-.25)<.001);
        w.mode(0,false,true,2000);require(w.report(3000)["decks"][0]["paintsPerSecond"].isVoid());w.mode(0,true,true,10000);w.painted(0,10000);require(static_cast<int>(w.report(10500)["decks"][0]["intervalMs"]["count"])==0);
        w.mode(0,true,false,11000);w.painted(0,11050);require(w.report(12000)["decks"][0]["paintsPerSecond"].isVoid());w.reset(false);w.painted(0,12000);require(!w.enabled);
        syzygy::writeJson(File(args[1]),syzygy::object({{"status","PASS"},{"boundedSamples",128},{"checks","Empty/invalid/rollover/reset; visible moving paints, pause/resume and hidden guards"}}));return 0;
    }if(args.size()==2&&args[0]=="--local-sync-tests"){const auto result=syzygy::localSyncTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}
        if(args.size()==2&&args[0]=="--cursor-presence-tests"){const auto result=syzygy::cursorPresenceTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}
        if(args.size()==2&&args[0]=="--follow-journal-tests"){const auto result=syzygy::followJournalTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}
        if(args.size()==2&&args[0]=="--sync-carry-tests"){const auto result=syzygy::syncCarryTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}
        if(args.size()==2&&args[0]=="--grid-journal-tests"){const auto result=syzygy::gridJournalTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}
        if(args.size()==2&&args[0]=="--jog-journal-tests"){const auto result=syzygy::jogJournalTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}
        if(args.size()==2&&args[0]=="--cue-journal-tests"){const auto result=syzygy::cueJournalTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}
        if(args.size()==2&&args[0]=="--native-timing-tests"){const auto result=syzygy::nativeTimingTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}
        if(args.size()==2&&args[0]=="--shared-analysis-tests"){const auto result=syzygy::sharedAnalysisTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}
        if(args.size()==2&&args[0]=="--deck-timeline-tests"){const auto result=syzygy::deckTimelineTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}
        if(args.size()==2&&args[0]=="--journal-tests"){const auto result=syzygy::journalTests();syzygy::writeJson(File(args[1]),result);return result["status"].toString()=="PASS"?0:1;}
        if(args.size()==3){const auto input=syzygy::readJson(File(args[1]));var result;if(args[0]=="--jump-fixture")result=syzygy::gridJumpFixture(input);else if(args[0]=="--sync-fixture")result=syzygy::syncFixture(input);else if(args[0]=="--clock-fixture")result=syzygy::clockFixture(input);else if(args[0]=="--servo-fixture")result=syzygy::servoFixture(input);else if(args[0]=="--stamp-fixture")result=syzygy::stampFixture(input);else return 2;syzygy::writeJson(File(args[2]),result);return 0;}
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}return 2;
}
