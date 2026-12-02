#pragma once

// Runs only in an isolated acceptance profile with a simulated audio child.
inline var exerciseInpulse500(Booth& booth){
    auto& panel=*booth.midiPanel;
    Array<var> checks;
    bool passed=true;
    const auto check=[&](const char* name,bool ok){
        passed&=ok;
        checks.add(syzygy::object({{"case",name},{"status",ok?"PASS":"FAIL"}}));
    };
    const auto input=[&](int status,int number,int value){
        const unsigned char bytes[]{static_cast<unsigned char>(status),static_cast<unsigned char>(number),static_cast<unsigned char>(value)};
        if(auto packet=syzygy::MidiPacket::parse(bytes,3)){panel.enqueue(*packet);panel.drain();}
    };
    const auto press=[&](int status,int number){input(status,number,127);input(status,number,0);};
    panel.inpulse.onClick();
    check("Install from MIDI panel",panel.router.name=="DJControl Inpulse 500"&&panel.layered.getToggleState()&&panel.router.bindings.size()==68);
    const auto installed=JSON::toString(panel.router.save());
    panel.inpulse.onClick();
    check("Repeat installation preserves profile",JSON::toString(panel.router.save())==installed);
    {syzygy::MidiPanel reopened;check("Reload saved mappings",JSON::toString(reopened.router.save())==installed);}

    auto& a=booth.decks[0];auto& c=booth.decks[2];
    press(0x91,7);check("Left PLAY",a.playing&&!c.playing);
    press(0x91,7);check("Left PAUSE",!a.playing);
    input(0x91,6,127);check("Held CUE auditions",a.cueHeld&&a.playing);
    input(0x81,6,51);check("Note Off releases CUE",!a.cueHeld&&!a.playing);
    input(0xb1,14,1);press(0x91,44);
    check("Encoder clockwise and push starts eight-beat loop",a.wave.loopActive&&a.loopBeats==8&&std::abs(a.wave.loopEnd-a.wave.loopStart-4)<.001);
    input(0xb1,14,127);check("Counterclockwise resizes active loop",a.wave.loopActive&&a.loopBeats==4&&std::abs(a.wave.loopEnd-a.wave.loopStart-2)<.001);
    press(0x91,44);check("Second push exits",!a.wave.loopActive);
    press(0x96,7);check("Left pad eight creates Cue H",a.wave.hotCues[7].has_value()&&!c.wave.hotCues[7]);
    input(0xb1,8,127);input(0xb1,40,127);
    check("14-bit pitch fader",std::abs(booth.rate[0].getValue()-1.1)<.0001);
    input(0x91,8,127);input(0xb1,10,2);
    check("Note touch and CC rotation scratch without changing tempo",a.jog.active()&&a.jog.scratch()&&std::abs(booth.rate[0].getValue()-1.1)<.0001);
    input(0x81,8,0);check("Touch release stops gesture",!a.jog.active());

    press(0x94,3);press(0x95,3);
    check("Shift + Vinyl switches independently to C and D",panel.router.layers==std::array<int,2>{2,3}&&a.vinyl.getToggleState());
    press(0x91,7);check("Banked transport",c.playing&&!a.playing);press(0x91,7);
    input(0xb2,0,64);check("Right physical fader operates deck D",std::abs(booth.channels[3].fader.getValue()-64./127)<.001);
    input(0xb2,4,127);input(0xb2,36,127);check("Right 14-bit high EQ operates D",booth.channels[3].hi.getValue()==booth.channels[3].hi.getMaximum());
    const bool wasCue=booth.channels[3].cue.getToggleState();
    press(0x92,12);check("Right PFL selects private D CUE",booth.channels[3].cue.getToggleState()!=wasCue);
    press(0x97,0);check("Right banked pad creates D Cue A",booth.decks[3].wave.hotCues[0].has_value()&&!booth.decks[1].wave.hotCues[0]);
    panel.inpulse.onClick();check("Repeat install keeps active banks",panel.router.layers==std::array<int,2>{2,3});

    // An existing custom axis consumes two CCs, one of which overlaps the
    // factory filter. A modifier reserves a third physical control.
    syzygy::MidiRouter custom;
    custom.name="Personal";
    syzygy::MidiBinding axis;axis.target="control:master.gain";axis.source={1,1,19,0};axis.mode="cc14";axis.lsb=33;
    syzygy::MidiBinding button;button.target="d0@cdj-3000x:play";button.source={0,3,54,0};button.modifier=syzygy::MidiPacket{0,1,6,1};
    custom.bind(axis);custom.bind(button);
    const int added=syzygy::addInpulse500Mappings(custom);
    check("Custom target, modifier, LSB and routing preserved",added==65&&custom.bindings[0].lsb==33&&custom.bindings[1].modifier==button.modifier&&custom.name=="Personal"&&!custom.layered);
    return syzygy::object({{"status",passed?"PASS":"FAIL"},{"checks",checks},{"simulation",true},{"audioDeviceOpened",false},{"midiDeviceOpened",false}});
}
