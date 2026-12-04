#pragma once
#include "MidiPanel.h"
namespace syzygy {
inline juce::var midiRouterTests(){juce::Array<juce::var> rows;const auto all=[&](const char* name,const std::function<void()>& test){try{test();rows.add(object({{"case",name},{"status","PASS"}}));}catch(const std::exception& e){rows.add(object({{"case",name},{"status","FAIL"},{"error",e.what()}}));}};
    const auto require=[](bool yes,const char* why){if(!yes)throw std::runtime_error(why);};
    const auto bind=[](juce::String target,int type,int number,juce::String mode="button"){MidiBinding b;b.target=target;b.source={type,0,number,0};b.mode=mode;return b;};
    all("MIDI normalization",[&]{const unsigned char off[]{0x82,60,127},zero[]{0x92,60,0},pitch[]{0xe3,127,127},bad[]{0x90,200,2},clock[]{0xf8};
        const auto p=MidiPacket::parse(pitch,3);require(p&&p->value==16383&&p->channel==3&&p->type==2,"Pitch wheel decode");require(MidiPacket::parse(off,3)->value==0&&MidiPacket::parse(zero,3)->value==0,"Note release normalization");require(!MidiPacket::parse(bad,3)&&!MidiPacket::parse(clock,1),"Invalid MIDI accepted");});
    all("Duplicate down / release",[&]{MidiRouter r;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};r.bind(bind("d0@cdj-3000x:play",0,60));r.accept({0,0,60,127});r.accept({0,0,60,127});r.accept({0,0,60,0});require(events.size()==2&&events[0].kind=="down"&&events[1].kind=="up","Duplicate note toggled the action");});
    all("Modifier priority and release",[&]{MidiRouter r;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};r.bind(bind("d0@cdj-3000x:play",0,60));auto cue=bind("d0@cdj-3000x:cue",0,60);cue.modifier=MidiPacket{0,0,63,1};r.bind(cue);r.accept({0,0,63,127});r.accept({0,0,60,127});r.accept({0,0,63,0});r.accept({0,0,60,0});require(events.size()==2&&events[0].target==cue.target&&events[1].target==cue.target&&events[1].kind=="up","Modifier did not release its held cue");});
    all("Deck banks preserve release destination",[&]{MidiRouter r;r.layered=true;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};r.bind(bind("d0@cdj-3000x:cue",0,60));r.bind(bind("midi:deck-left",0,62));r.accept({0,0,60,127});r.accept({0,0,62,127});r.accept({0,0,62,127});require(r.layers[0]==2,"Duplicate bank event switched twice");require(events.size()==2&&events[1].target=="d0@cdj-3000x:cue"&&events[1].kind=="up","Bank did not release old deck");r.accept({0,0,62,0});r.accept({0,0,60,0});r.accept({0,0,60,127});require(events.back().target=="d2@cdj-3000x:cue","Bank did not route deck C");require(r.route("mx@djm-a9:ch0.fader")=="mx@djm-a9:ch2.fader"&&r.route("midi:d0.loop-size")=="midi:d2.loop-size","Mixer/loop bank translation");r.releaseAll();require(events.back().kind=="up"&&events.back().target=="d2@cdj-3000x:cue","Disconnect released wrong deck");});
    all("Held SHIFT supports repeated deck-bank presses",[&]{MidiRouter r;r.layered=true;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};auto bank=bind("midi:deck-left",0,62);bank.modifier=MidiPacket{0,0,63,1};r.bind(bank);r.bind(bind("d0@cdj-3000x:cue",0,60));
        r.accept({0,0,60,127});r.accept({0,0,63,127});r.accept({0,0,62,127});require(r.layers[0]==2,"SHIFT bank did not select C");require(events.size()==2&&events.back().target=="d0@cdj-3000x:cue"&&events.back().kind=="up","Bank failed to release old deck CUE");r.accept({0,0,62,127});require(r.layers[0]==2,"Duplicate bank down switched twice");r.accept({0,0,62,0});r.accept({0,0,62,127});require(r.layers[0]==0,"Bank handoff forgot still-held SHIFT");r.accept({0,0,62,0});r.accept({0,0,60,0});r.accept({0,0,60,127});require(events.back().target=="d0@cdj-3000x:cue","Repeated bank did not route back to A");r.releaseAll();
        r.accept({0,0,62,127});require(r.layers[0]==0,"Disconnect preserved stale SHIFT");r.accept({0,0,62,0});r.accept({0,0,63,127});r.accept({0,0,62,127});require(r.layers[0]==2,"Fresh SHIFT did not work after reset");});
    all("SHIFT survives alternating left and right bank handoffs",[&]{MidiRouter r;r.layered=true;auto left=bind("midi:deck-left",0,62);left.modifier=MidiPacket{0,0,63,1};auto right=bind("midi:deck-right",0,61);right.modifier=left.modifier;r.bind(left);r.bind(right);r.accept({0,0,63,127});
        const std::array<int,4> notes{62,61,62,61};const std::array<std::array<int,2>,4> expected{{{2,1},{2,3},{0,3},{0,1}}};for(size_t i=0;i<notes.size();++i){r.accept({0,0,notes[i],127});require(r.layers==expected[i],"Alternating bank selected wrong intermediate deck pair");r.accept({0,0,notes[i],0});}require(r.layers[0]==0&&r.layers[1]==1,"Held modifier was lost between left/right banks");r.accept({0,0,63,0});r.accept({0,0,62,127});require(r.layers[0]==0,"Released SHIFT still selected bank");});
    all("SHIFT release keeps physical button ownership until release",[&]{MidiRouter r;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};r.bind(bind("d0@cdj-3000x:play",0,60));auto cue=bind("d0@cdj-3000x:cue",0,60);cue.modifier=MidiPacket{0,0,63,1};r.bind(cue);r.accept({0,0,63,127});r.accept({0,0,60,127});r.accept({0,0,63,0});require(events.size()==2&&events.back().target==cue.target&&events.back().kind=="up","SHIFT failed to release CUE");r.accept({0,0,60,127});require(events.size()==2,"SHIFT release reassigned a still-held button to PLAY");r.accept({0,0,60,0});require(events.size()==2,"Cancelled press emitted another release");r.accept({0,0,60,127});r.accept({0,0,60,0});require(events.size()==4&&events[2].target=="d0@cdj-3000x:play"&&events[2].kind=="down"&&events[3].kind=="up","Fresh unshifted press did not work");});
    all("Trigger chord cannot fall through on duplicate down",[&]{MidiRouter r;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};r.bind(bind("d0@cdj-3000x:play",0,60));auto hot=bind("d0@cdj-3000x:hotcue0",0,60,"trigger");hot.modifier=MidiPacket{0,0,63,1};r.bind(hot);r.accept({0,0,63,127});r.accept({0,0,60,127});r.accept({0,0,63,0});r.accept({0,0,60,127});require(events.size()==2&&events[0].target==hot.target&&events[1].kind=="up","Trigger duplicate switched to plain mapping");r.accept({0,0,60,0});r.accept({0,0,60,127});require(events.size()==3&&events.back().target=="d0@cdj-3000x:play","Fresh press after trigger cancellation lost");});
    all("Bank handoff does not re-press held old-deck CUE",[&]{MidiRouter r;r.layered=true;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};r.bind(bind("d0@cdj-3000x:cue",0,60));r.bind(bind("midi:deck-left",0,62));r.accept({0,0,60,127});r.accept({0,0,62,127});require(r.layers[0]==2&&events.size()==2&&events.back().target=="d0@cdj-3000x:cue"&&events.back().kind=="up","Old bank release incorrect");r.accept({0,0,60,127});require(events.size()==2,"Repeated old physical hold activated new-deck CUE");r.accept({0,0,60,0});r.accept({0,0,60,127});require(events.size()==3&&events.back().target=="d2@cdj-3000x:cue","Fresh CUE did not use new bank");r.accept({0,0,62,127});require(r.layers[0]==2,"Held bank button switched again");r.releaseAll();});
    all("Cancelled inverted CC button retains its original release threshold",[&]{MidiRouter r;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};auto plain=bind("d0@cdj-3000x:play",1,22);plain.threshold=64;plain.invert=true;r.bind(plain);auto cue=plain;cue.target="d0@cdj-3000x:cue";cue.modifier=MidiPacket{0,0,63,1};r.bind(cue);r.accept({0,0,63,127});r.accept({1,0,22,0});r.accept({0,0,63,0});r.accept({1,0,22,1});require(events.size()==2,"Inverted held CC fell through after SHIFT");r.accept({1,0,22,127});r.accept({1,0,22,0});require(events.size()==3&&events.back().target==plain.target,"Inverted CC release did not allow next press");});
    all("Full input reset clears physical press ownership",[&]{MidiRouter r;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};r.bind(bind("d0@cdj-3000x:cue",0,60));r.accept({0,0,60,127});r.releaseAll();r.accept({0,0,60,127});require(events.size()==3&&events.back().kind=="down","Reconnected input inherited old physical latch");r.accept({0,0,60,0});require(events.size()==4&&events.back().kind=="up","Reconnected release lost");});
    all("SYNC and tempo-master targets follow deck banks",[&]{MidiRouter r;r.layered=true;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};r.bind(bind("d0@cdj-3000x:sync",0,60));r.bind(bind("d0@cdj-3000x:master",0,61));r.bind(bind("midi:deck-left",0,62));r.accept({0,0,62,127});r.accept({0,0,62,0});require(events.size()==1&&events[0].target=="midi:deck-left"&&events[0].kind=="up","Bank release missing");events.clear();r.accept({0,0,60,127});r.accept({0,0,60,0});r.accept({0,0,61,127});require(events.size()==3&&events[0].target=="d2@cdj-3000x:sync"&&events[0].kind=="down"&&events[1].kind=="up"&&events[2].target=="d2@cdj-3000x:master","SYNC/master bank mapping failed");});
    all("Single-side bank change preserves other held controls",[&]{
        MidiRouter r;r.layered=true;
        std::vector<MidiRouter::Event> events;
        r.emit=[&](const auto& event){events.push_back(event);};
        auto left=bind("d0@cdj-3000x:cue",0,60);
        auto right=bind("d1@cdj-3000x:cue",0,61);
        auto bank=bind("midi:deck-left",0,62);
        bank.modifier=MidiPacket{0,0,63,1};
        auto fixed=bind("d0@cdj-3000x:jog/touch",0,60);
        fixed.fixedDeck=true;
        fixed.inputId="fixed-player";
        for(const auto& binding:{left,right,bank,fixed})r.bind(binding);
        r.accept({0,0,60,127});
        r.accept({0,0,61,127});
        r.accept({0,0,60,127},fixed.inputId,false);
        r.accept({0,0,63,127});
        events.clear();
        r.accept({0,0,62,127});
        require(r.layers==std::array<int,2>{2,1},"Left bank changed the right deck");
        require(events.size()==1&&events[0].target==left.target&&events[0].kind=="up",
                "Left bank change released an unrelated CUE or jog touch");
        r.accept({0,0,60,127});
        require(events.size()==1,"A duplicate old CUE press reached the new deck");
        r.accept({0,0,61,0});
        r.accept({0,0,60,0},fixed.inputId,false);
        require(events.size()==3&&events[1].target==right.target&&events[1].kind=="up"
                &&events[2].target==fixed.target&&events[2].kind=="up","Unchanged controls lost their physical releases");
        r.accept({0,0,60,0});
        r.accept({0,0,60,127});
        require(events.size()==4&&events.back().target=="d2@cdj-3000x:cue","Fresh CUE did not reach deck C");
    });
    all("Pair bank change keeps unrelated encoder state",[&]{
        MidiRouter r;r.layered=true;
        std::vector<MidiRouter::Event> events;
        r.emit=[&](const auto& event){events.push_back(event);};
        auto jog=bind("d1@cdj-3000x:jogtop",2,0,"jog-position14");
        auto master=bind("control:master.gain",1,16,"cc14");
        master.lsb=48;
        for(const auto& binding:{jog,master})r.bind(binding);
        r.accept({2,0,0,4096});
        r.accept({2,0,0,4224});
        r.accept({1,0,16,64});
        r.accept({1,0,48,0});
        events.clear();
        r.switchBank("pair");
        require(r.layers==std::array<int,2>{2,3}&&events.size()==1&&events.back().target==jog.target
                &&events.back().kind=="up","Changing both banks failed to release the old jog");
        r.accept({2,0,0,5000});
        require(events.size()==1,"New deck inherited the old jog position");
        r.accept({2,0,0,5128});
        r.accept({1,0,48,127});
        require(events.size()==3&&events[1].target=="d3@cdj-3000x:jogtop"&&events[1].value==1.
                &&events[2].target==master.target&&std::abs(events[2].value-8319./16383.)<1e-9,
                "Pair switch reset unrelated master CC state or lost the new jog route");
    });
    all("Deck bank pitch pickup affects only the reassigned fader",[&]{
        MidiRouter r;
        r.layered=true;
        r.pickupPosition=[](const auto&){return .5;};
        std::vector<MidiRouter::Event> events;
        r.emit=[&](const auto& event){events.push_back(event);};
        auto left=bind("d0@cdj-3000x:tempo",1,16,"cc14");
        left.lsb=48;
        left.invert=true;
        r.bind(left);
        r.bind(bind("d1@cdj-3000x:tempo",1,17,"absolute"));
        r.accept({1,0,16,15});
        r.accept({1,0,48,0});
        require(events.size()==1&&events.back().kind=="abs","First assignment should move immediately");
        events.clear();
        r.switchBank("left");
        r.accept({1,0,16,44});
        require(events.empty(),"Reassignment inherited an old LSB value");
        r.accept({1,0,48,127});
        r.accept({1,0,17,100});
        r.accept({1,0,16,80});
        r.accept({1,0,16,81});
        require(events.size()==4&&events[0].target=="d2@cdj-3000x:tempo"&&events[0].kind=="pickup"
                &&events[1].target=="d1@cdj-3000x:tempo"&&events[1].kind=="abs"
                &&events[2].kind=="pickup-complete"&&events[3].kind=="abs"
                &&std::abs(events[3].value-(1.-10495./16383.))<1e-9,
                "Pitch did not cross the destination before taking over, or disturbed the unchanged fader");
    });
    all("Encoder encodings",[&]{require(MidiRouter::relative("relative-2c",127)==-1&&MidiRouter::relative("relative-2c",1)==1&&MidiRouter::relative("relative-2c",0)==0,"Two's complement");require(MidiRouter::relative("relative-offset",63)==-1&&MidiRouter::relative("relative-offset",65)==1,"Offset");require(MidiRouter::relative("relative-signed",65)==-1&&MidiRouter::relative("relative-signed",1)==1,"Signed magnitude");});
    all("CC14 waits for both halves / inversion",[&]{MidiRouter r;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};auto b=bind("control:master.gain",1,1,"cc14");b.lsb=33;r.bind(b);r.accept({1,0,1,127});require(events.empty(),"CC14 dispatched incomplete value");r.accept({1,0,33,127});require(events.size()==1&&events.back().value==1,"CC14 maximum");b.invert=true;r.bind(b);r.accept({1,0,33,127});r.accept({1,0,1,127});require(events.back().value==0,"CC14 inversion");});
    all("Learned CC14 keeps both messages of the pickup movement silent",[&]{
        MidiRouter r;
        r.pickupPosition=[](const auto&){return 8250./16383.;};
        std::vector<MidiRouter::Event> events;
        r.emit=[&](const auto& event){events.push_back(event);};
        auto level=bind("control:master.gain",1,16,"cc14");
        level.source.value=100;
        level.lsb=48;
        r.bindLearned(level);
        r.accept({1,0,16,90});
        require(events.empty(),"Learn or an incomplete CC14 applied a position");
        r.accept({1,0,48,0});
        require(events.size()==1&&events.back().kind=="pickup","First full position did not wait for pickup");
        events.clear();
        r.accept({1,0,16,64});
        r.accept({1,0,48,127}); // The complete position is still above 8250.
        require(events.empty(),"A stale fine value completed pickup prematurely");
        r.accept({1,0,16,30});
        r.accept({1,0,48,5}); // The crossing movement itself must stay silent.
        require(events.size()==1&&events.back().kind=="pickup-complete",
                "Both messages of the crossing movement must be silent");
        r.accept({1,0,48,10});
        require(events.size()==2&&events.back().kind=="abs"
                &&std::abs(events.back().value-3850./16383.)<1e-9,"Next fine-only movement did not take control");
    });
    all("CC14 overlap rejects without changing profile",[&]{MidiRouter r;auto b=bind("control:master.gain",1,1,"cc14");b.lsb=33;r.bind(b);bool rejected=false;try{r.bind(bind("d0@cdj-3000x:tempo",1,33,"absolute"));}catch(...){rejected=true;}require(rejected&&r.bindings.size()==1,"Overlapping LSB mapping accepted");});
    all("Pitch wheel and trigger",[&]{MidiRouter r;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};r.bind(bind("d1@cdj-3000x:tempo",2,0,"absolute"));r.bind(bind("d0@cdj-3000x:play",1,22,"trigger"));r.accept({2,0,0,16383});require(events.back().value==1,"Pitch normalization");r.accept({1,0,22,127});r.accept({1,0,22,127});require(events.size()==3&&events[1].kind=="down"&&events[2].kind=="up","Trigger press edge");});
    all("Jog touch gates top versus edge",[&]{MidiRouter r;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};r.bind(bind("d0@cdj-3000x:jog/touch",0,64));r.bind(bind("d0@cdj-3000x:jogtop",1,17,"jog-2c"));r.accept({1,0,17,1});require(events.back().target=="d0@cdj-3000x:jog","Untouched top did not route to edge");r.accept({0,0,64,127});r.accept({1,0,17,127});require(events.back().target=="d0@cdj-3000x:jogtop"&&events.back().value==-1,"Touched jog routing");r.releaseAll();require(events.back().kind=="up","Jog release missing");});
    all("Position14 wrap / centred speed",[&]{MidiRouter r;std::vector<MidiRouter::Event> events;r.emit=[&](const auto& e){events.push_back(e);};r.bind(bind("d0@cdj-3000x:jogtop",2,0,"jog-position14"));r.accept({2,0,0,16380});require(events.empty(),"Position14 first value moved audio");r.accept({2,0,0,4});require(events.size()==1&&std::abs(events.back().value-.0625)<1e-9,"Position14 wrap");auto speed=bind("d1@cdj-3000x:jog",1,18,"jog-speed");r.bind(speed);events.clear();r.accept({1,0,18,64});require(events.back().kind=="speed"&&events.back().value==0,"Jog speed neutral");r.accept({1,0,18,127});require(events.back().value==4,"Jog speed upper bound");});
    all("r45 schema round trip",[&]{MidiRouter r;r.name="Inpulse / test";r.layered=true;auto b=bind("midi:d0.loop-size",1,16,"relative-2c");b.sensitivity=.5;b.modifier=MidiPacket{0,0,63,1};r.bind(b);MidiRouter copy;copy.load(juce::JSON::parse(juce::JSON::toString(r.save())));require(copy.bindings.size()==1&&copy.bindings[0].sensitivity==.5&&copy.bindings[0].modifier&&copy.layered&&copy.name==r.name,"Profile round-trip changed metadata");});
    all("Unsupported import is atomic",[&]{MidiRouter r;r.bind(bind("d0@cdj-3000x:play",0,60));auto value=r.save();(*value["profile"]["bindings"].getArray())[0].getDynamicObject()->setProperty("target","unknown:unimplemented-control");bool rejected=false;try{r.load(value);}catch(...){rejected=true;}require(rejected&&r.bindings.size()==1&&r.bindings[0].target=="d0@cdj-3000x:play","Import lost supported mappings");});
    all("Invalid / duplicate import is atomic",[&]{MidiRouter r;r.bind(bind("d0@cdj-3000x:play",0,60));auto value=r.save();auto* rows=value["profile"]["bindings"].getArray();rows->add((*rows)[0].clone());bool rejected=false;try{r.load(value);}catch(...){rejected=true;}require(rejected&&r.bindings.size()==1,"Duplicate accepted");});
    all("Removing a MIDI mapping preserves other controls",[&]{
        std::vector<MidiRouter::Event> events;
        MidiPanel panel;
        auto& router=panel.router;
        router.bindings.clear();
        router.emit=[&](const auto& event){events.push_back(event);};
        const auto play=bind("d0@cdj-3000x:play",0,60);
        auto shifted=bind("d0@cdj-3000x:cue",0,60);
        shifted.modifier=MidiPacket{0,0,63,1};
        auto other=bind("d1@cdj-3000x:cue",0,61);
        other.inputId="second-player";
        auto fader=bind("control:master.gain",1,16,"cc14");
        fader.lsb=48;
        const auto jog=bind("d1@cdj-3000x:jogtop",2,0,"jog-position14");
        for(const auto& binding:{play,shifted,other,fader,jog})router.bind(binding);
        panel.table.updateContent();
        panel.table.selectRow(1);
        router.accept({0,0,63,127});
        router.accept({0,0,60,127});
        router.accept({0,0,61,127},other.inputId,false);
        router.accept({1,0,16,64});
        router.accept({2,0,0,4096});
        router.accept({2,0,0,4224});
        events.clear();
        panel.remove.onClick();
        require(router.bindings.size()==4&&events.size()==1&&events.back().target==shifted.target
                &&events.back().kind=="up","Removing a CUE released unrelated controls");
        router.accept({0,0,60,127});
        router.accept({0,0,60,0});
        require(events.size()==1,"The removed mapping's held button triggered another action");
        router.accept({0,0,60,127});
        router.accept({0,0,60,0});
        router.accept({0,0,61,0},other.inputId,false);
        router.accept({1,0,48,127});
        router.accept({2,0,0,4352});
        require(events.size()==6&&events[1].target==play.target&&events[1].kind=="down"
                &&events[2].target==play.target&&events[2].kind=="up"
                &&events[3].target==other.target&&events[3].kind=="up"
                &&events[4].target==fader.target&&std::abs(events[4].value-8319./16383.)<1e-9
                &&events[5].target==jog.target&&events[5].value==1.,
                "A held button, partial fader value or jog position was lost after removing another mapping");
    });
    all("MIDI Learn waits for CC button presses and accepts axis zero",[&]{
        MidiPanel panel;
        panel.router.bindings.clear();
        const auto deliver=[&](int number,int value){panel.consumePacket({1,0,number,value},{},true);};
        require(panel.chooseTarget("d0@cdj-3000x:play"),"Play target is missing");
        deliver(41,0);
        require(panel.router.bindings.empty(),"Another CC button's release stole MIDI Learn");
        deliver(42,127);
        require(panel.router.bindings.size()==1&&panel.router.bindings.back().source.number==42,
                "The intended CC button press did not bind");

        require(panel.chooseTarget("mx@djm-a9:ch0.fader"),"Fader target is missing");
        deliver(43,0);
        require(panel.router.bindings.size()==2&&panel.router.bindings.back().source.number==43,
                "A fader at its minimum did not bind");

        panel.invert.setToggleState(true,juce::dontSendNotification);
        require(panel.chooseTarget("d0@cdj-3000x:cue"),"CUE target is missing");
        deliver(44,127);
        require(panel.router.bindings.size()==2,"An inverted CC button learned its inactive value");
        deliver(45,0);
        require(panel.router.bindings.size()==3&&panel.router.bindings.back().source.number==45
                &&panel.router.bindings.back().invert,"An active-low CC button did not bind");
    });
    all("Bounded ingress overflow releases CUE",[&]{MidiPanel p;std::vector<MidiRouter::Event> events;p.router.bindings.clear();p.router.emit=[&](const auto& e){events.push_back(e);};p.router.bind(bind("d0@cdj-3000x:cue",0,60));p.router.accept({0,0,60,127});for(int i=0;i<3000;++i)p.enqueue({1,0,1,i%128});p.drain();require(events.size()==2&&events.back().kind=="up"&&p.status.getText().contains("overload"),"Overflow did not release held controls");p.disconnect();});
    all("Ingress drain preserves controller values",[&]{MidiPanel p;std::vector<MidiRouter::Event> events;p.router.bindings.clear();p.router.emit=[&](const auto& e){events.push_back(e);};p.router.bind(bind("control:master.gain",1,7,"absolute"));for(int i=0;i<1000;++i)p.enqueue({1,0,7,i%128});p.drain();require(events.size()==1000&&std::abs(events.back().value-(999%128)/127.)<1e-9,"Queue reordered controller events");p.disconnect();});
    bool pass=true;for(const auto& row:rows)pass&=row["status"].toString()=="PASS";return object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"midiDeviceOpened",false},{"rows",rows}});
}
}
