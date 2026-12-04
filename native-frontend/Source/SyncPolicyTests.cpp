#include "SessionTests.h"
#include "SyncPolicy.h"
#include "MusicalGrid.h"
#include "ScheduleWindow.h"
#include "QuantizationSetting.h"
namespace syzygy {
juce::var gridJumpFixture(const juce::var& input){
    const auto* rows=input.getArray();if(!rows)throw std::runtime_error("Expected jump cases");juce::Array<juce::var> output;
    for(const auto& row:*rows){Grid g;g.bpm=row["bpm"];g.origin=row["origin"];g.variable=row["variable"];if(auto* beats=row["gridBeats"].getArray())for(const auto& b:*beats)g.beats.push_back(b);
        const auto result=g.jump(row["pos"],row["playing"],row["rate"],row["leadMs"],row["beats"],row["loopStartSec"].isVoid()?std::nullopt:std::optional<double>(row["loopStartSec"]),row["loopEndSec"].isVoid()?std::nullopt:std::optional<double>(row["loopEndSec"]));
        output.add(result?object({{"pos",result->position},{"loopStartSec",result->loopStart?juce::var(*result->loopStart):juce::var{}},{"loopEndSec",result->loopEnd?juce::var(*result->loopEnd):juce::var{}}}):juce::var{});
    }return output;
}
juce::var gridJumpTests(){
    const auto require=[](bool ok){if(!ok)throw std::runtime_error("Grid jump contract failed");};Grid g{120,0,{},false};
    auto r=g.jump(5,true,1.2,250,4,4.,6.);require(r&&std::abs(r->position-7.3)<1e-9&&*r->loopStart==6&&*r->loopEnd==8);
    r=g.jump(.2,false,1,900,-8,.1,1.1);require(r&&std::abs(r->position-.1)<1e-9&&*r->loopStart==0&&*r->loopEnd==1);
    require(!g.jump(0,false,1,0,-4));r=g.jump(5,false,-2,1000,2);require(r&&r->position==6);
    g={120,0,{0,.5,1.1,1.9,2.7,3.6},true};r=g.jump(.8,false,1,0,1);require(r&&std::abs(r->position-1.5)<1e-9);r=g.jump(r->position,false,1,0,-1);require(r&&std::abs(r->position-.8)<1e-9);
    g={120,0,{0,1,2,3,4,4.1,4.2,4.3,4.4},true};const auto saved=g.beats;r=g.jump(3.9,false,1,0,4,0.,4.);require(r&&std::abs(r->position-4.39)<1e-9&&*r->loopStart==4&&std::abs(*r->loopEnd-4.4)<1e-9);
    r=g.jump(11.9,true,1,0,4,0.,4.);require(r&&std::abs(r->position-5.19)<1e-9&&g.beats==saved);
    g={120,.3,{.3,.8,1.4},true};r=g.jump(.1,false,1,0,-4);require(r&&r->position==0);
    require(!g.jump(1,true,1,std::numeric_limits<double>::quiet_NaN(),4)&&!g.jump(1,false,1,0,4,1.,.5));g.beats={0,1,.5};require(!g.jump(1,true,1,0,2));
    return object({{"status","PASS"},{"scope","Pure jump lead, boundary, variable spacing/loop cycles, round-trip and malformed-grid guards; no audio device"}});
}
juce::var launchQuantizationTests(){
    const auto require=[](bool ok){if(!ok)throw std::runtime_error("Launch quantization contract failed");};
    require(withinScheduleWindow(121000,1000,true));require(!withinScheduleWindow(121000.001,1000,true));
    require(withinScheduleWindow(11000,1000,false));require(!withinScheduleWindow(11000.001,1000,false));
    require(withinScheduleWindow(17000,1000,true)&&!withinScheduleWindow(17000,1000,false));
    require(withinScheduleWindow(-1000,1000,true));require(!withinScheduleWindow(std::numeric_limits<double>::infinity(),1000,true));
    require(!withinScheduleWindow(1000,std::numeric_limits<double>::quiet_NaN(),true));
    for(int value=1;value<=12;++value){const auto q=QuantizationSetting::decode(value);require(q.encode()==value&&q.division>=1&&q.division<=6);require((q.mode()==LaunchQuantization::off)==(value>6));require(!q.enabled||static_cast<int>(q.jumpMode())<=4);}
    require(!QuantizationSetting::valid(0)&&!QuantizationSetting::valid(13)&&!QuantizationSetting::valid(1.5));
    SyncPolicy p;p.now=1100;p.horizon=100;p.master=0;auto& d=p.decks[0];
    d.loaded=true;d.bpm=120;d.origin=1;d.rate=1;d.anchorSession=1000;d.anchorPosition=1;
    require(p.scheduleAt(LaunchQuantization::off)==1200);
    require(p.scheduleAt(LaunchQuantization::beat)==1500);
    require(p.scheduleAt(LaunchQuantization::quarter)==1250);
    p.now=1400;require(p.scheduleAt(LaunchQuantization::beat)==1500);
    p.now=1400.000001;require(p.scheduleAt(LaunchQuantization::beat)==2000);
    p.now=1100;require(p.scheduleAt(LaunchQuantization::fourBars)==9000);
    d.rate=-1;require(p.scheduleAt(LaunchQuantization::beat)==1500);
    d.loaded=false;require(p.scheduleAt(LaunchQuantization::beat)==1200);d.loaded=true;
    d.bpm=0;require(p.scheduleAt(LaunchQuantization::beat)==1200);d.bpm=120;
    p.master=-1;require(p.scheduleAt(LaunchQuantization::beat)==1200);p.master=0;
    const auto nan=std::numeric_limits<double>::quiet_NaN();
    d.anchorPosition=nan;require(!p.scheduleAt(LaunchQuantization::beat));require(p.scheduleAt(LaunchQuantization::off)==1200);d.anchorPosition=1;
    p.horizon=-1;require(!p.scheduleAt(LaunchQuantization::beat));p.horizon=100;
    p.now=nan;require(!p.scheduleAt(LaunchQuantization::off));p.now=1100;
    p.horizon=std::numeric_limits<double>::infinity();require(!p.scheduleAt(LaunchQuantization::beat));
    require(SyncPolicy::quantizedAt(123,0,nan,LaunchQuantization::beat)==123);
    const Grid variable{120,0,{0,.5,1.25,2.,2.75,3.5},true};
    p.now=1525;p.horizon=100;d.playing=true;d.origin=0;d.anchorPosition=.5;d.rate=1;
    require(p.scheduleAt(LaunchQuantization::beat,&variable)==1750);
    require(p.scheduleAt(LaunchQuantization::off,&variable)==1625);
    require(p.scheduleAt(LaunchQuantization::bar,&variable)==3250);
    p.now=1350;require(p.scheduleAt(LaunchQuantization::quarter,&variable)==1562.5);
    p.now=1650;require(p.scheduleAt(LaunchQuantization::beat,&variable)==1750);
    p.now=1200;d.anchorPosition=2.;d.rate=-2;require(p.scheduleAt(LaunchQuantization::beat,&variable)==1375);
    d.playing=false;require(p.scheduleAt(LaunchQuantization::beat,&variable)==p.scheduleAt(LaunchQuantization::beat));
    d.playing=true;const Grid constant{120,0,{},false};
    require(p.scheduleAt(LaunchQuantization::beat,&constant)==p.scheduleAt(LaunchQuantization::beat));
    const SyncLoopBounds regularLoop{.5,1.75};
    const auto nearDeadline=[&](double time,const SyncLoopBounds& loop){
        const auto placed=p.scheduleAt(LaunchQuantization::beat,&variable,loop);
        require(placed&&std::abs(*placed-time)<1e-8);
    };
    d.rate=1;d.anchorPosition=.5;
    p.now=2200;nearDeadline(3000,regularLoop); // Horizon is already in the next pass.
    p.now=1900;nearDeadline(2250,regularLoop); // Wait for the next pass downbeat.
    nearDeadline(2900,{.6,1.75}); // Wait past the unaligned entry to a real beat.
    p.now=2150;nearDeadline(2250,regularLoop);
    p.now=2130;nearDeadline(2500,{.5,2.0}); // Forward end is exclusive.
    p.now=1525;nearDeadline(1625,{.6,1.25}); // No beat inside the loop.
    d.rate=-1;d.anchorPosition=1.25;
    p.now=1900;nearDeadline(2250,regularLoop);
    d.anchorPosition=.9;p.now=1100;nearDeadline(2050,{.6,2.0}); // Reverse entry is exclusive.
    d.anchorPosition=2.3;nearDeadline(1200,regularLoop); // Reverse lead-in outside repeating span.
    require(!p.scheduleAt(LaunchQuantization::beat,&variable,SyncLoopBounds{2.,1.}));
    return object({{"status","PASS"},{"checks",79},{"scope","Pure scheduling boundaries, imported beat spacing, variable loop wraps and invalid-input guards; no UI or audio binding"}});
}
juce::var syncFixture(const juce::var& fixture){
    juce::Array<juce::var> rows;const auto* input=fixture.getArray();if(!input)throw std::runtime_error("Expected sync cases");
    for(const auto& item:*input){SyncPolicy p;p.master=item["master"];p.now=item["now"];p.horizon=item["horizon"];p.launchAt=item["launchAt"];
        const auto* ds=item["decks"].getArray();if(!ds||ds->size()!=4)throw std::runtime_error("Expected four sync decks");
        for(int i=0;i<4;++i){const auto& s=ds->getReference(i);auto& d=p.decks[static_cast<size_t>(i)];d.loaded=s["loaded"];d.playing=s["playing"];d.sync=s["sync"];d.vinyl=s["vinyl"];d.bpm=s["bpm"];d.origin=s["origin"];d.rate=s["rate"];d.position=s["position"];d.horizonPosition=s["horizonPosition"];d.anchorSession=s["anchorSession"];d.anchorPosition=s["anchorPosition"];d.held=s["held"];d.heldLocal=s["heldLocal"];d.heldTransport=s["heldTransport"];d.heldRate=s["heldRate"];d.loadKey=s["loadKey"].toString().toStdString();}
        const int deck=item["deck"];if(deck<0||deck>=4)throw std::runtime_error("Invalid sync deck");const auto op=item["op"].toString();juce::var result;
        if(op=="carry"||op=="carry-finish"){
            const auto source=item["pending"];SyncPendingAction pending;pending.transport=source["transport"];pending.peer=source["peer"].toString().toStdString();pending.loadKey=source["loadKey"].toString().toStdString();pending.sequence=static_cast<juce::int64>(source["seq"]);
            pending.placement={deck,source["at"],source["pos"],source["rate"],source["playing"],source["launch"],source["seamless"],source["ramp"],source["slide"]};
            const auto change=item["change"];auto carry=p.carry(deck,item["wanted"],pending,{change["at"],change["from"],change["to"]},item["self"].toString().toStdString());
            if(op=="carry-finish"){p.now=item["callbackAt"];auto& d=p.decks[static_cast<size_t>(deck)];d.sync=item["callbackSync"];d.playing=item["callbackPlaying"];d.loadKey=item["callbackLoadKey"].toString().toStdString();carry.plan=p.finishCarry(deck,carry,item["callbackPeer"].toString().toStdString(),item["callbackSeq"]);}
            juce::Array<juce::var> events;for(const auto& e:carry.plan)events.add(object({{"deck",e.deck},{"at",e.at},{"pos",e.position},{"rate",e.rate},{"playing",e.playing},{"launch",e.launch},{"seamless",e.seamless},{"ramp",e.ramp},{"slide",e.slide}}));
            const char* kind=carry.kind==SyncCarryResult::Kind::transport?"transport":carry.kind==SyncCarryResult::Kind::realign?"realign":carry.kind==SyncCarryResult::Kind::deferred?"deferred":"none";
            result=object({{"kind",kind},{"events",events},{"dueAt",carry.dueAt}});
        }
        else if(op=="schedule"){
            const int mode=item["quantization"];if(mode<0||mode>6)throw std::runtime_error("Invalid quantization mode");
            if(const auto at=p.scheduleAt(static_cast<LaunchQuantization>(mode)))result=*at;
        }
        else if(op=="retime")result=SyncPolicy::retime(item["eventAt"],item["changeAt"],item["from"],item["to"],p.now);
        else if(op=="rate"){if(static_cast<int>(item["leader"])<0||static_cast<int>(item["leader"])>=4)throw std::runtime_error("Invalid sync leader");const auto value=SyncPolicy::rateFor(p.decks[static_cast<size_t>(static_cast<int>(item["leader"]))],p.decks[static_cast<size_t>(deck)]);if(value)result=*value;}
        else if(op=="target")result=p.target(deck,item["allowStopped"]);
        else if(op=="master"){const auto value=p.automaticMaster(deck,item["willPlay"]);if(value)result=*value;}
        else if(op=="follow"){juce::Array<juce::var> changes;for(const auto& c:p.followers(deck))changes.add(object({{"deck",c.deck},{"rate",c.rate},{"carry",c.carry},{"updatePitch",c.updatePitch}}));result=changes;}
        else {juce::Array<juce::var> events;const auto plan=op=="enable"?p.enableStopped(deck):p.align(deck,op=="launch");for(const auto& e:plan)events.add(object({{"deck",e.deck},{"at",e.at},{"pos",e.position},{"rate",e.rate},{"playing",e.playing},{"launch",e.launch},{"seamless",e.seamless},{"ramp",e.ramp},{"slide",e.slide}}));result=events;}
        rows.add(result);
    }return rows;
}
juce::var syncCarryTests(){
    juce::Array<juce::var> rows;
    const auto require=[](bool ok){if(!ok)throw std::runtime_error("Carry invariant failed");};
    const auto run=[&](const char* name,const std::function<void()>& test){try{test();rows.add(object({{"case",name},{"status","PASS"}}));}catch(const std::exception& e){rows.add(object({{"case",name},{"status","FAIL"},{"error",juce::String(e.what())}}));}};
    const auto base=[](){SyncPolicy p;p.now=10000;p.horizon=100;p.launchAt=10030;p.master=0;auto& a=p.decks[0];a.loaded=a.playing=true;a.bpm=120;a.position=5;a.rate=1.25;auto& b=p.decks[1];b.loaded=b.sync=b.held=true;b.bpm=126;b.position=3;b.horizonPosition=3.1;b.loadKey="load-a";return p;};
    const auto pending=[](){SyncPendingAction v;v.peer="aaaa";v.loadKey="load-a";v.sequence=12;v.placement={1,12000,7.5,1.,true,false,false,true,0};return v;};
    const SyncFollowChange change{10000,1,1.25};
    run("Future transport keeps landing and flags while retiming",[&]{const auto p=base();const auto r=p.carry(1,1.2,pending(),change,"aaaa");require(r.kind==SyncCarryResult::Kind::transport&&r.plan.size()==1&&r.plan[0].at==11600&&r.plan[0].position==7.5&&r.plan[0].rate==1.2&&r.plan[0].ramp&&r.plan[0].playing&&r.plan[0].slide==0);});
    run("Wrong load, owner, switch, deck and expired intent cannot carry",[&]{for(int n=0;n<9;++n){auto p=base();auto v=pending();if(n==0)p.decks[1].loaded=false;if(n==1)p.decks[1].sync=false;if(n==2)p.decks[1].held=false;if(n==3)v.loadKey="load-b";if(n==4)v.peer="bbbb";if(n==5)v.sequence=0;if(n==6)v.placement.at=p.now;if(n==7)v.placement.deck=2;if(n==8)v.loadKey.clear();require(p.carry(1,1.2,v,change,"aaaa").kind==SyncCarryResult::Kind::none);}const auto p=base();require(p.carry(-1,1.2,pending(),change,"aaaa").kind==SyncCarryResult::Kind::none&&p.carry(4,1.2,pending(),change,"aaaa").kind==SyncCarryResult::Kind::none&&p.carry(1,1.2,pending(),change,"").kind==SyncCarryResult::Kind::none);});
    run("Malformed numeric state cannot escape as a transport",[&]{const auto p=base();for(const double rate:{0.,9.,std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity()})require(p.carry(1,rate,pending(),change,"aaaa").kind==SyncCarryResult::Kind::none);for(int n=0;n<5;++n){auto v=pending();if(n==0)v.placement.position=-1;if(n==1)v.placement.position=std::numeric_limits<double>::quiet_NaN();if(n==2)v.placement.rate=0;if(n==3)v.placement.slide=3;if(n==4)v.placement.at=std::numeric_limits<double>::infinity();require(p.carry(1,1.2,v,change,"aaaa").kind==SyncCarryResult::Kind::none);}});
    run("Source nonpositive-rate retiming and present-time clamp are preserved",[&]{const auto p=base();require(p.carry(1,1.2,pending(),{10000,0,1.25},"aaaa").plan[0].at==12000&&p.carry(1,1.2,pending(),{10000,1,0},"aaaa").plan[0].at==12000&&p.carry(1,1.2,pending(),{100,.01,1},"aaaa").plan[0].at==p.now);});
    run("A running correction is rebuilt; missing leader falls back to retiming",[&]{auto p=base();p.decks[1].playing=true;auto v=pending();v.placement.slide=2;const auto rebuilt=p.carry(1,1.2,v,change,"aaaa");require(rebuilt.kind==SyncCarryResult::Kind::realign&&rebuilt.plan.size()==2&&rebuilt.plan[0].slide==1&&rebuilt.plan[1].slide==2);p.decks[0].bpm=0;const auto fallback=p.carry(1,1.2,v,change,"aaaa");require(fallback.kind==SyncCarryResult::Kind::transport&&fallback.plan.size()==1&&fallback.plan[0].slide==0);});
    run("Deferred loop alignment waits and rechecks exact intent and track",[&]{auto p=base();p.decks[1].playing=true;auto v=pending();v.transport=false;const auto deferred=p.carry(1,1.2,v,change,"aaaa");require(deferred.kind==SyncCarryResult::Kind::deferred&&deferred.plan.empty()&&deferred.dueAt==12030);p.now=12029;require(p.finishCarry(1,deferred,"aaaa",12).empty());p.now=12030;require(p.finishCarry(1,deferred,"aaaa",12).size()==2);require(p.finishCarry(1,deferred,"bbbb",12).empty()&&p.finishCarry(1,deferred,"aaaa",13).empty());for(int n=0;n<4;++n){auto q=p;if(n==0)q.decks[1].sync=false;if(n==1)q.decks[1].playing=false;if(n==2)q.decks[1].loadKey="load-b";if(n==3)q.decks[1].loaded=false;require(q.finishCarry(1,deferred,"aaaa",12).empty());}});
    bool pass=true;for(const auto& row:rows)pass&=row["status"].toString()=="PASS";return object({{"status",pass?"PASS":"FAIL"},{"rows",rows},{"audioDeviceOpened",false},{"midiDeviceOpened",false}});
}

}
