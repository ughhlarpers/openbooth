#pragma once
#include "MidiPreset.h"

namespace syzygy {
inline int addCdj3000Mappings(MidiRouter& candidate,const juce::String& inputId,int deck,int channel,bool reserveLegacy=false){
    jassert(inputId.isNotEmpty()&&juce::isPositiveAndBelow(deck,4)&&juce::isPositiveAndBelow(channel,16));
    const auto start=candidate.bindings.size();
    const auto prefix="d"+juce::String(deck)+"@cdj-3000x:";
    struct Control { const char* name; int note; };
    static constexpr Control buttons[]{
        {"play",0x00},{"cue",0x01},{"quantize",0x06},{"temporeset",0x09},{"temporange",0x0a},
        {"mastertempo",0x0b},{"jogmode/toggle",0x0c},{"master",0x15},{"sync",0x16},
        {"jog/touch",0x17},{"loopin",0x23},{"loopout",0x24},{"reloop",0x25},
        {"beatloop4",0x2c},{"beatloop8",0x2d},{"beatjumpr",0x36},{"beatjumpl",0x37}
    };
    for(const auto& button:buttons)
        addUnassignedMidiBinding(candidate,inputId,prefix+button.name,0,channel,button.note,"button",-1,true,reserveLegacy);
    for(const auto& size:beatLoopSizes)
        if(size.note>=0)addUnassignedMidiBinding(candidate,inputId,prefix+size.midiAction,0,channel,size.note,"button",-1,true,reserveLegacy);
    // The quarter-beat selector exists on screen and in MIDI Learn. The
    // hardware messages start at a half beat and alternate right/left.
    for(size_t index=1;index<beatJumpSizes.size();++index){
        const auto& size=beatJumpSizes[index];
        const int note=firstFixedBeatJumpNote+2*static_cast<int>(index-1);
        addUnassignedMidiBinding(candidate,inputId,prefix+"screen/jump="+size.argument,0,channel,note,"button",-1,true,reserveLegacy);
        addUnassignedMidiBinding(candidate,inputId,prefix+"screen/jump=-"+size.argument,0,channel,note+1,"button",-1,true,reserveLegacy);
    }
    for(int slot=0;slot<8;++slot)
        addUnassignedMidiBinding(candidate,inputId,prefix+"hotcue"+juce::String(slot),0,channel,0x1b+slot,"button",-1,true,reserveLegacy);
    const MidiPacket filter{0,channel,0x14,1};
    const auto usesPort=[&](const MidiBinding& b){
        return b.inputId==inputId||(reserveLegacy&&b.inputId.isEmpty());
    };
    // A learned Track Filter action belongs to the user. Otherwise use the
    // normal modifier mechanism, which isolates the gesture by port and channel.
    if(std::none_of(candidate.bindings.begin(),candidate.bindings.end(),[&](const auto& b){
        return usesPort(b)&&b.source==filter;
    })){
        for(int destination=0;destination<4;++destination){
            const MidiPacket pad{0,channel,0x1b+destination,0};
            if(std::any_of(candidate.bindings.begin(),candidate.bindings.end(),[&](const auto& b){
                return usesPort(b)&&b.source==pad&&b.modifier&&*b.modifier==filter;
            }))continue;
            MidiBinding shortcut;
            shortcut.inputId=inputId;
            shortcut.source=pad;
            shortcut.modifier=filter;
            shortcut.target="midi:cdj-deck-"+juce::String(destination);
            candidate.bind(std::move(shortcut));
        }
    }
    addUnassignedMidiBinding(candidate,inputId,prefix+"tempo",1,channel,0x1d,"center-7bit",-1,true,reserveLegacy);
    addUnassignedMidiBinding(candidate,inputId,prefix+"jogtop",1,channel,0x10,"jog-speed",-1,true,reserveLegacy);
    addUnassignedMidiBinding(candidate,inputId,prefix+"jog",1,channel,0x30,"jog-speed",-1,true,reserveLegacy);
    return static_cast<int>(candidate.bindings.size()-start);
}

inline int addDjmA9Mappings(MidiRouter& candidate,const juce::String& inputId,int channel,bool reserveLegacy=false){
    jassert(inputId.isNotEmpty()&&juce::isPositiveAndBelow(channel,16));
    const auto start=candidate.bindings.size();
    const auto add=[&](const juce::String& name,int type,int number,const char* mode){
        addUnassignedMidiBinding(candidate,inputId,"mx@djm-a9:"+name,type,channel,number,mode,-1,true,reserveLegacy);
    };
    static constexpr int stripCC[][6]{
        {0x01,0x02,0x03,0x04,0x05,0x11}, {0x06,0x07,0x08,0x09,0x0a,0x12},
        {0x0c,0x0e,0x0f,0x15,0x16,0x13}, {0x50,0x51,0x5c,0x52,0x53,0x14}
    };
    static constexpr const char* controls[]{"trim","eqHi","eqMid","eqLo","color","fader"};
    for(int strip=0;strip<4;++strip){
        const auto prefix="ch"+juce::String(strip)+".";
        for(int control=0;control<6;++control)
            add(prefix+controls[control],1,stripCC[strip][control],control==5?"absolute":"center-7bit");
        add(prefix+"cue",0,0x0a+strip,"state");
        add("fx.route."+juce::String(strip),0,1+strip,"button");
#if defined(SYZYGY_SOURCE_ONLY)
        add(prefix+"xfassign",1,0x41+strip,"center-7bit");
#endif
    }
#if defined(SYZYGY_SOURCE_ONLY)
    add("xf.pos",1,0x0b,"center-7bit");
    add("xf.curve",1,0x5f,"center-7bit");
#endif
    add("fx.route.4",0,0x08,"button");
    addUnassignedMidiBinding(candidate,inputId,"control:master.gain",1,channel,0x18,"absolute");
    add("hpa.level",1,0x1a,"absolute");
    add("hpa.mix",1,0x1b,"absolute");
    add("scfx.param",1,0x6c,"absolute");
    static constexpr const char* colors[]{"space","dubecho","crush","sweep","noise","filter"};
    static constexpr int colorNotes[]{0x55,0x69,0x6a,0x6b,0x56,0x57};
    for(size_t i=0;i<std::size(colors);++i)add("scfx."+juce::String(colors[i]),0,colorNotes[i],"state");
    add("fx.depth",1,0x5b,"absolute");
    add("fx.freqHi",1,0x66,"state");
    add("fx.freqMid",1,0x67,"state");
    add("fx.freqLow",1,0x68,"state");
    add("fx.beatl",1,0x4c,"button");
    add("fx.beatr",1,0x4d,"button");
    add("fx.autotap",1,0x45,"button");
    add("fx.tap",1,0x4e,"button");
    struct Effect { int cc; int index; };
    static constexpr Effect effects[]{
        {0x2a,0},{0x37,1},{0x33,2},{0x2b,3},{0x3e,4},{0x36,5},{0x32,7},
        {0x39,8},{0x3b,9},{0x3a,14},{0x35,10},{0x2e,11},{0x2f,15},{0x3d,16}
    };
    for(const auto effect:effects)add("fx.effect."+juce::String(effect.index),1,effect.cc,"button");
    return static_cast<int>(candidate.bindings.size()-start);
}
}
