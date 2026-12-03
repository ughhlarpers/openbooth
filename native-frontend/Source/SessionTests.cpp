#include "SessionTests.h"
#include "ServoPolicy.h"
#include "SharedHandoff.h"
#include <array>
namespace syzygy {
juce::var stampFixture(const juce::var& fixture){juce::Array<juce::var> rows;for(const auto& row:*fixture.getArray()){std::optional<EventStamp> previous;if(row["previous"].isObject())previous=eventStamp(row["previous"]);const auto next=eventStamp(row["next"]);rows.add(juce::var(newer(previous,next)));}return rows;}
juce::var clockFixture(const juce::var& fixture){juce::Array<juce::var> output;
    if(auto* cases=fixture.getArray())for(const auto& test:*cases){SessionClock clock;juce::Array<juce::var> rows,callbacks;clock.onStep=[&](double delta){callbacks.add(object({{"kind","step"},{"delta",delta}}));};clock.onReference=[&](double delta){callbacks.add(object({{"kind","reference"},{"delta",delta}}));};
        for(const auto& step:*test["steps"].getArray()){
            if(!step["audioLive"].isVoid())clock.audioLive=step["audioLive"];if(!step["held"].isVoid())clock.held=step["held"];if(!step["peerCount"].isVoid())clock.peerCount=step["peerCount"];
            const auto op=step["op"].toString();if(op=="sample"){const auto a=step["times"];clock.addSample(a[0],a[1],a[2],a[3],step["authority"]);}else if(op=="reference")clock.referenceChanged(step["host"]);else if(op=="slew")clock.slew(step["dt"]);
            rows.add(object({{"offset",clock.offset},{"targetOffset",clock.targetOffset},{"rtt",clockNumber(clock.rtt())},{"jitter",clock.jitter()},{"spread",clockNumber(clock.targetSpreadMs())},{"pending",clock.pendingCorrectionMs()},{"synced",clock.synced()},{"settled",clock.settled()},{"congested",clock.congested},{"congestedSince",clock.congestedSince},{"carriedMs",clock.carriedMs},{"lastStepAt",clockNumber(clock.lastStepAt)},{"referenceFresh",clock.referenceFresh},{"sampleCount",static_cast<int>(clock.samples.size())},{"targetCount",static_cast<int>(clock.targetLog.size())},{"rttBucketCount",static_cast<int>(clock.rttMins.size())},{"horizon",clock.horizon()},{"horizonWanted",clock.horizonWanted()},{"stepPending",clock.stepPending()},{"callbacks",callbacks}}));
        }output.add(rows);
    }return output;
}
juce::var servoFixture(const juce::var& fixture){juce::Array<juce::var> result;
    for(const auto& test:*fixture.getArray()){
        const auto d=test["deck"];ServoState deck;deck.playing=d["playing"];deck.hasTrack=d["track"];deck.snapDeferredNoted=d["snapDeferredNoted"];deck.anchorPos=d["anchorPos"];deck.anchorSession=d["anchorSession"];deck.rate=d["rate"];deck.clockTrim=d["clockTrim"];deck.servoErr=d["servoErr"];deck.bigErrSince=d["bigErrSince"];deck.driftMs=d["driftMs"];deck.servoAt=d["servoAt"];if(!d["placedAt"].isVoid())deck.placedAt=static_cast<double>(d["placedAt"]);
        juce::Array<juce::var> rows;
        for(const auto& c:*test["calls"].getArray()){
            ServoInput input;input.renderedPosition=c["renderedPosition"];input.renderedContextTime=c["contextTime"];input.renderedTrim=c["renderedTrim"].isVoid()?std::numeric_limits<double>::quiet_NaN():static_cast<double>(c["renderedTrim"]);input.sessionAtRender=c["sessionAtRender"];input.sessionNow=c["sessionNow"];input.localNow=c["localNow"];input.lastClockStep=c["lastClockStep"];input.targetSpreadMs=c["targetSpreadMs"].isVoid()?std::numeric_limits<double>::infinity():static_cast<double>(c["targetSpreadMs"]);input.jitterMs=c["jitterMs"];input.pendingCorrectionMs=c["pendingCorrectionMs"];input.correlated=c["correlated"];input.settled=c["settled"];input.stepPending=c["stepPending"];input.held=c["held"];
            const auto action=servo(deck,input);const auto seen=deck.engineSeen?object({{"pos",deck.engineSeen->pos},{"ctxTime",deck.engineSeen->contextTime},{"trim",deck.engineSeen->trim}}):juce::var{};
            rows.add(object({{"action",static_cast<int>(action)},{"engineSeen",seen},{"clockTrim",deck.clockTrim},{"servoErr",deck.servoErr},{"bigErrSince",deck.bigErrSince},{"driftMs",deck.driftMs},{"servoAt",deck.servoAt},{"snapDeferredNoted",deck.snapDeferredNoted}}));
        }result.add(rows);
    }return result;
}
juce::var journalTests(){juce::Array<juce::var> rows;
    const auto run=[&](const char* name,const std::function<void()>& test){try{test();rows.add(object({{"case",name},{"status","PASS"}}));}catch(const std::exception& e){rows.add(object({{"case",name},{"status","FAIL"},{"error",juce::String(e.what())}}));}};
    const auto require=[](bool value,const char* text){if(!value)throw std::runtime_error(text);};
    const auto fact=[](juce::String peer,int seq,double at,double value){return object({{"t","control"},{"path","ch0.fader"},{"peer",peer},{"seq",seq},{"at",at},{"value",value},{"ramp",12}});};
    run("Handoff keeps exact sample ranges and uses variable downbeats without inferring phrase length",[&]{
        HandoffTrack track{juce::String::repeatedString("a",64),480000,24000,true,
            {{juce::String::repeatedString("1",32),{},0,0,240000},
             {juce::String::repeatedString("2",32),"Odd bridge",5,240000,384000}}};
        const auto decoded=HandoffTrack::decode(track.encode());
        require(decoded&&decoded->sections[1].name()=="Odd bridge"&&decoded->surrounding(239999).second->start==240000,
                "Five-bar section geometry changed");
        require(!decoded->surrounding(384000).first,"Section end must be exclusive");
        Grid variable{120,0,{0,.46,.97,1.43,1.91,2.45},true};
        require(handoffDownbeat(variable,45840,24000)==1.91,"Variable downbeat incorrectly assumed constant timing");
        require(!handoffDownbeat(variable,28800,24000)&&!handoffDownbeat(variable,96000,24000),
                "Off-beat or unobserved variable timing was inferred");
        track.sections[1].start-=1;
        require(!HandoffTrack::decode(track.encode()),"Overlapping sections were accepted");
    });
    run("Handoff replay, wrong owners, expiry and new track loads cannot replace state",[&]{
        const auto id=juce::String::repeatedString("a",64),entry=juce::String::repeatedString("1",32);
        HandoffTrack track{id,240000,24000,true,{{entry,{},0,0,240000}}};
        const auto load=object({{"peer","aaaa"},{"seq",15},{"identity",id}});
        const auto packet=object({{"t","handoff-state"},{"version",1},{"peer","aaaa"},{"seq",20},
            {"deck",0},{"loadSeq",15},{"at",1000.},{"expires",5000.},{"track",track.encode()},
            {"bpm",120.},{"downbeat",0},{"entry",entry},{"ready",true},{"armed",false}});
        juce::var state;
        require(acceptHandoffPacket(state,packet,load,"aaaa",1001,25),"Valid handoff rejected");
        require(!acceptHandoffPacket(state,packet,load,"aaaa",1002,25),"Duplicate handoff was accepted");
        auto older=packet.clone();
        older.getDynamicObject()->setProperty("seq",19);
        require(!acceptHandoffPacket(state,older,load,"aaaa",1003,25),"Older readiness won");
        state=juce::var{};
        require(!acceptHandoffPacket(state,packet,load,"bbbb",1001,25),"Wrong owner published a handoff");
        require(!acceptHandoffPacket(state,packet,load,"aaaa",5000,25),"Expired readiness accepted");
        auto replacement=load.clone();
        replacement.getDynamicObject()->setProperty("seq",16);
        require(!acceptHandoffPacket(state,packet,replacement,"aaaa",1001,25),"Old load revived readiness");
    });
    run("Sequence supersedes an older same-author event",[&]{ControlJournal j;j.ingest(fact("aaaa",2,100,.2));j.ingest(fact("aaaa",1,200,.8));require(static_cast<double>(j.winner("ch0.fader")["value"])==.2,"Old sequence restored a value");});
    run("Competing authors use time and peer tie-break",[&]{ControlJournal j;j.ingest(fact("aaaa",20,100,.2));j.ingest(fact("bbbb",1,100,.7));require(j.winner("ch0.fader")["peer"].toString()=="bbbb","Tie-break changed");});
    run("Clock-step conflict converges through all delivery permutations",[&]{const std::array<juce::var,3> events{fact("aaaa",1,200,.8),fact("bbbb",1,150,.7),fact("aaaa",2,100,.2)};std::array<int,3> order{0,1,2};do{ControlJournal j;for(auto i:order)j.ingest(events[static_cast<size_t>(i)]);require(j.winner("ch0.fader")["peer"].toString()=="bbbb","Delivery order selected a different winner");}while(std::next_permutation(order.begin(),order.end()));});
    run("Snapshot keeps losing-author sequence metadata",[&]{ControlJournal j;j.ingest(fact("aaaa",2,100,.2));j.ingest(fact("bbbb",1,150,.7));ControlJournal restored;for(const auto& f:j.snapshot())restored.ingest(f);restored.ingest(fact("aaaa",1,200,.8));require(restored.winner("ch0.fader")["peer"].toString()=="bbbb"&&restored.snapshot().size()==2,"Snapshot lost sequence protection");});
    run("Duplicate facts are inert; explicit repair restores corrupt values",[&]{ControlJournal j;j.ingest(fact("aaaa",1,100,.2));const auto repaired=fact("aaaa",1,100,.7);require(j.ingest(repaired)==ControlJournal::Result::duplicate,"Duplicate changed value");require(j.ingest(repaired,true)==ControlJournal::Result::changed&&static_cast<double>(j.winner("ch0.fader")["value"])==.7,"Repair did not restore value");});
    run("VINYL is a discrete shared deck switch",[&]{
        auto e=fact("aaaa",1,100,0);
        auto* o=e.getDynamicObject();o->setProperty("path","deck3.jogMode");o->setProperty("ramp",0);
        require(validControl(e),"CDJ mode rejected");o->setProperty("value",1);require(validControl(e),"VINYL rejected");
        o->setProperty("value",.5);require(!validControl(e),"Fractional mode accepted");
        o->setProperty("value",0);o->setProperty("ramp",12);require(!validControl(e),"Mode ramp accepted");
        o->setProperty("ramp",0);o->setProperty("path","deck4.jogMode");require(!validControl(e),"Nonexistent deck accepted");
    });
    run("Private monitors and unsupported channels never become shared facts",[&]{ControlJournal j;for(const auto* path:{"master.gain","cue.gain","ch0.cue","ch4.fader","phones.level"}){auto e=fact("aaaa",1,100,.5);e.getDynamicObject()->setProperty("path",path);require(j.ingest(e)==ControlJournal::Result::invalid,"Private path was admitted");}require(j.snapshot().isEmpty(),"Private facts were retained");});
    run("Invalid values and stamps are rejected",[&]{ControlJournal j;const auto reject=[&](const char* key,juce::var value){auto e=fact("aaaa",1,100,.5);e.getDynamicObject()->setProperty(key,value);require(j.ingest(e)==ControlJournal::Result::invalid,"Malformed event was retained");};reject("value",2.);reject("value",std::numeric_limits<double>::quiet_NaN());reject("seq",.5);reject("seq",0);reject("at",std::numeric_limits<double>::infinity());reject("ramp",-1);reject("peer","BAD");});
    run("Master Tempo switches validate without admitting private controls",[&]{ControlJournal j;auto e=fact("aaaa",1,100,0);e.getDynamicObject()->setProperty("path","deck0.masterTempo");e.getDynamicObject()->setProperty("ramp",0);require(j.ingest(e)==ControlJournal::Result::changed,"Valid switch rejected");for(const auto* path:{"deck4.masterTempo","deck0.masterTempo.extra","deck00.masterTempo","deck0.cue","deck0.mastertempo"}){auto bad=e.clone();bad.getDynamicObject()->setProperty("path",path);require(j.ingest(bad)==ControlJournal::Result::invalid,"Unsupported switch accepted");}auto bad=e.clone();bad.getDynamicObject()->setProperty("value",.4);require(j.ingest(bad)==ControlJournal::Result::invalid,"Fractional switch accepted");bad=e.clone();bad.getDynamicObject()->setProperty("ramp",12);require(j.ingest(bad)==ControlJournal::Result::invalid,"Ramped switch accepted");});
    run("Master Tempo authors, duplicates and snapshots converge",[&]{const auto make=[&](juce::String peer,int seq,double at,int value){auto e=fact(peer,seq,at,value);e.getDynamicObject()->setProperty("path","deck3.masterTempo");e.getDynamicObject()->setProperty("ramp",0);return e;};const std::array<juce::var,4> events{make("aaaa",1,200,1),make("bbbb",1,150,0),make("aaaa",2,100,1),make("bbbb",2,150,1)};std::array<int,4> order{0,1,2,3};do{ControlJournal j;for(auto i:order)j.ingest(events[static_cast<size_t>(i)]);ControlJournal restored;for(const auto& e:j.snapshot())restored.ingest(e);restored.ingest(events[0]);const auto w=restored.winner("deck3.masterTempo");require(w["peer"].toString()=="bbbb"&&static_cast<int>(w["seq"])==2&&static_cast<int>(w["value"])==1,"Switch recovery changed winner");}while(std::next_permutation(order.begin(),order.end()));});
    run("Quantization setting validates atomic division and OFF state",[&]{ControlJournal j;for(int d=0;d<4;++d)for(int v=1;v<=12;++v){auto e=fact("aaaa",v,100,v);e.getDynamicObject()->setProperty("path","deck"+juce::String(d)+".quantize");e.getDynamicObject()->setProperty("ramp",0);require(j.ingest(e)==ControlJournal::Result::changed,"Quantization setting rejected");}for(const auto* path:{"deck4.quantize","deck0.quantize.extra","deck00.quantize","deck0.privateQuantize"})require(!sharedControlPath(path),"Invalid setting path admitted");require(!validSharedControlValue("deck0.quantize",0)&&!validSharedControlValue("deck0.quantize",13)&&!validSharedControlValue("deck0.quantize",1.5),"Invalid setting admitted");auto bad=fact("aaaa",99,100,4);bad.getDynamicObject()->setProperty("path","deck0.quantize");require(j.ingest(bad)==ControlJournal::Result::invalid,"Ramped setting admitted");});
    run("Quantization snapshot/replay keeps both division and OFF winner",[&]{const auto make=[&](juce::String peer,int seq,double at,int value){auto e=fact(peer,seq,at,value);e.getDynamicObject()->setProperty("path","deck0.quantize");e.getDynamicObject()->setProperty("ramp",0);return e;};const std::array<juce::var,3> events{make("aaaa",1,200,6),make("bbbb",1,150,11),make("aaaa",2,100,3)};std::array<int,3> order{0,1,2};do{ControlJournal j;for(int i:order)j.ingest(events[static_cast<size_t>(i)]);ControlJournal restored;for(const auto& e:j.snapshot())restored.ingest(e);restored.ingest(events[0]);const auto w=restored.winner("deck0.quantize");require(w["peer"].toString()=="bbbb"&&static_cast<int>(w["value"])==11,"Obsolete setting restored");}while(std::next_permutation(order.begin(),order.end()));});
    run("Full shared control snapshot fits the receiver limit",[&]{
        ControlJournal j;
        juce::StringArray paths{"session.masterDeck","xf.pos","xf.curve"};
        for(int d=0;d<4;++d){
            for(const auto* field:{"trim","eqHi","eqMidHi","eqLo","color","fader","xfassign"})paths.add("ch"+juce::String(d)+"."+field);
            for(const auto* field:{"masterTempo","jogMode","syncOn","quantize"})paths.add("deck"+juce::String(d)+"."+field);
        }
        for(const auto* path:fxControlPaths)paths.add(path);
        for(const auto* path:colorControlPaths)paths.add(path);
        for(const auto& path:paths)for(int author=0;author<=sharedControlAuthorLimit;++author){
            auto e=fact("p"+juce::String(author).paddedLeft('0',3),1,100,path=="fx.bpm"?120:1);
            e.getDynamicObject()->setProperty("path",path);
            e.getDynamicObject()->setProperty("ramp",instantControlPath(path)?0:12);
            const auto result=j.ingest(e);
            require((result==ControlJournal::Result::invalid)==(author==sharedControlAuthorLimit),"Author bound changed");
        }
        require(j.snapshot().size()==sharedControlFactLimit,"Snapshot exceeds or fails to cover wire capacity");
        ControlJournal restored;
        for(const auto& e:j.snapshot())restored.ingest(e);
        require(restored.snapshot().size()==sharedControlFactLimit&&restored.current().size()==paths.size(),
                "Capacity recovery dropped controls");
        require(j.snapshot(ControlJournal::SnapshotScope::legacy,false).size()==51*sharedControlAuthorLimit&&
                j.snapshot(ControlJournal::SnapshotScope::jogModes).size()==4*sharedControlAuthorLimit&&
                j.snapshot(ControlJournal::SnapshotScope::all,false).size()==55*sharedControlAuthorLimit,
                "Capability-filtered snapshot has wrong control count");
    });
    run("Shared FX schema accepts exact units and rejects unknown/private values",[&]{ControlJournal j;for(const auto* path:fxControlPaths){auto e=fact("aaaa",1,100,juce::String(path)=="fx.bpm"?120:1);e.getDynamicObject()->setProperty("path",path);e.getDynamicObject()->setProperty("ramp",0);require(j.ingest(e)==ControlJournal::Result::changed,"FX field rejected");}const auto reject=[&](const char* path,double v){auto e=fact("aaaa",2,200,v);e.getDynamicObject()->setProperty("path",path);e.getDynamicObject()->setProperty("ramp",0);require(j.ingest(e)==ControlJournal::Result::invalid,"Malformed FX value accepted");};reject("fx.select",17);reject("fx.select",.5);reject("fx.beats",.3);reject("fx.depth",1.1);reject("fx.time",-.1);reject("fx.on",.5);reject("fx.bpm",0);reject("fx.source",4);reject("fx.assign",17);reject("fx.assign",3.5);reject("fx.privateCue",1);require(j.current().size()==12,"FX field count changed");});
    run("Atomic FX assignment retains ordering through snapshot replay",[&]{const auto make=[&](juce::String peer,int seq,double at,int mask){auto e=fact(peer,seq,at,mask);e.getDynamicObject()->setProperty("path","fx.assign");e.getDynamicObject()->setProperty("ramp",0);return e;};const std::array<juce::var,3> events{make("aaaa",1,200,16),make("bbbb",1,150,3),make("aaaa",2,100,8)};std::array<int,3> order{0,1,2};do{ControlJournal j;for(int i:order)j.ingest(events[static_cast<size_t>(i)]);ControlJournal restored;for(const auto& e:j.snapshot())restored.ingest(e);restored.ingest(events[0]);const auto w=restored.winner("fx.assign");require(w["peer"].toString()=="bbbb"&&static_cast<int>(w["value"])==3,"Obsolete master assignment reappeared");}while(std::next_permutation(order.begin(),order.end()));});
    run("Sound Color FX validates off and selected types without private paths",[&]{ControlJournal j;for(int type=-1;type<=5;++type){auto e=fact("aaaa",type+2,100,type);e.getDynamicObject()->setProperty("path","scfx.type");e.getDynamicObject()->setProperty("ramp",0);require(j.ingest(e)==ControlJournal::Result::changed,"Color selection rejected");}for(const auto* path:colorControlPaths){auto e=fact("bbbb",1,200,.5);e.getDynamicObject()->setProperty("path",path);e.getDynamicObject()->setProperty("ramp",0);require((j.ingest(e)==ControlJournal::Result::invalid)==(juce::String(path)=="scfx.type"),"Color scalar validation failed");}require(!validColorValue("scfx.type",6)&&!validColorValue("scfx.type",-2)&&!validColorValue("scfx.param",1.1)&&!validColorValue("scfx.on",1),"Unsupported Color value accepted");});
    run("Sound Color FX snapshots retain off tombstone and author order",[&]{ControlJournal j;const auto make=[&](int seq,int type){auto e=fact("aaaa",seq,100,type);e.getDynamicObject()->setProperty("path","scfx.type");e.getDynamicObject()->setProperty("ramp",0);return e;};j.ingest(make(1,5));j.ingest(make(2,-1));ControlJournal restored;for(const auto& e:j.snapshot())restored.ingest(e);restored.ingest(make(1,5));require(static_cast<int>(restored.winner("scfx.type")["value"])==-1,"Old selection restored after OFF");});
    run("SYNC switches and master validate as discrete shared state",[&]{ControlJournal j;for(int d=0;d<4;++d){auto e=fact("aaaa",d+1,100,1);e.getDynamicObject()->setProperty("path","deck"+juce::String(d)+".syncOn");e.getDynamicObject()->setProperty("ramp",0);require(j.ingest(e)==ControlJournal::Result::changed,"Sync switch rejected");auto bad=e.clone();bad.getDynamicObject()->setProperty("value",.5);require(j.ingest(bad)==ControlJournal::Result::invalid,"Fractional sync accepted");}for(int d=0;d<4;++d){auto e=fact("aaaa",d+5,100,d);e.getDynamicObject()->setProperty("path","session.masterDeck");e.getDynamicObject()->setProperty("ramp",0);require(j.ingest(e)==ControlJournal::Result::changed,"Master selection rejected");}for(const auto* path:{"deck4.syncOn","deck0.syncOn.extra","session.masterDeck.extra","deck0.cue"})require(!sharedControlPath(path),"Invalid/private sync path accepted");require(!validSharedControlValue("session.masterDeck",.5)&&!validSharedControlValue("session.masterDeck",4)&&!validSharedControlValue("session.masterDeck",-1),"Invalid master admitted");});
    run("SYNC/master conflict and snapshot order preserve winning authors",[&]{for(const auto* path:{"deck1.syncOn","session.masterDeck"}){std::array<juce::var,4> facts;for(int i=0;i<4;++i){facts[static_cast<size_t>(i)]=fact(i%2?"bbbb":"aaaa",i/2+1,i==0?200:i==2?100:150,i==3?1:0);facts[static_cast<size_t>(i)].getDynamicObject()->setProperty("path",path);facts[static_cast<size_t>(i)].getDynamicObject()->setProperty("ramp",0);}std::array<int,4> order{0,1,2,3};do{ControlJournal j;for(auto n:order)j.ingest(facts[static_cast<size_t>(n)]);ControlJournal restored;for(const auto& e:j.snapshot())restored.ingest(e);restored.ingest(facts[0]);require(restored.winner(path)["peer"].toString()=="bbbb"&&static_cast<int>(restored.winner(path)["seq"])==2,"SYNC recovery changed author winner");}while(std::next_permutation(order.begin(),order.end()));}});
    bool pass=true;for(const auto& row:rows)pass&=row["status"].toString()=="PASS";return object({{"status",pass?"PASS":"FAIL"},{"rows",rows},{"simulation",true},{"audioDeviceOpened",false}});
}
}
