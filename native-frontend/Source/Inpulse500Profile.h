#pragma once
#include "MidiPreset.h"

namespace syzygy {
// Add unassigned controls to a candidate profile. The caller persists the
// candidate before swapping it into the active router.
inline int addInpulse500Mappings(MidiRouter& candidate,const juce::String& inputId={},bool reserveLegacy=false){
    const auto initial=candidate.bindings.size();
    for(int side=0;side<2;++side){
        const auto deck="d"+juce::String(side)+"@cdj-3000x:";
        const auto midi="midi:d"+juce::String(side)+".";
        const auto strip="mx@djm-a9:ch"+juce::String(side)+".";
        const int channel=side+1,shifted=side+4,pads=side+6;
        const auto add=[&](juce::String target,int type,int ch,int number,const char* mode,int lsb=-1){
            addUnassignedMidiBinding(candidate,inputId,std::move(target),type,ch,number,mode,lsb,false,reserveLegacy);
        };

        add(deck+"play",0,channel,7,"button");
        add(deck+"cue",0,channel,6,"button");
        add(deck+"sync",0,channel,5,"button");
        add(deck+"master",0,shifted,5,"button");
        add(midi+"cue-set",0,shifted,6,"button");
        add(deck+"quantize",0,channel,2,"button");
        add(deck+"mastertempo",0,shifted,2,"button");
        add(deck+"jogmode/toggle",0,channel,3,"button");
        add(side==0?"midi:deck-left":"midi:deck-right",0,shifted,3,"button");
        add(deck+"loopin",0,channel,9,"button");
        add(deck+"loopout",0,channel,10,"button");
        add(midi+"loop-half",0,shifted,9,"button");
        add(midi+"loop-double",0,shifted,10,"button");
        add(midi+"loop-size",1,channel,14,"relative-2c");
        add(midi+"auto-loop",0,channel,44,"button");
        add(deck+"tempo",1,channel,8,"cc14",40);
        add(deck+"jog/touch",0,channel,8,"button");
        add(deck+"jog",1,channel,9,"jog-2c");
        add(deck+"jogtop",1,channel,10,"jog-2c");
        add(strip+"cue",0,channel,12,"button");
        add(strip+"fader",1,channel,0,"absolute");
        add(strip+"color",1,channel,1,"cc14",33);
        add(strip+"eqLo",1,channel,2,"cc14",34);
        add(strip+"eqMid",1,channel,3,"cc14",35);
        add(strip+"eqHi",1,channel,4,"cc14",36);
        add(strip+"trim",1,channel,5,"cc14",37);
        for(int slot=0;slot<8;++slot)add(deck+"hotcue"+juce::String(slot),0,pads,slot,"button");
    }
    return static_cast<int>(candidate.bindings.size()-initial);
}
}
