#pragma once
#include "MidiRouter.h"

namespace syzygy {
inline void addUnassignedMidiBinding(MidiRouter& candidate,const juce::String& inputId,
                             juce::String target,int type,int ch,int number,const char* mode,int lsb=-1,bool fixedDeck=false,bool reserveLegacy=false){
    MidiBinding binding;
    binding.target=std::move(target);
    binding.source={type,ch,number,0};
    binding.inputId=inputId;
    binding.mode=mode;
    binding.lsb=lsb;
    binding.fixedDeck=fixedDeck;
    const auto usesInput=[&](const MidiPacket& packet){
        return packet.type==type&&packet.channel==ch&&(packet.number==number||packet.number==lsb);
    };
    for(const auto& existing:candidate.bindings){
        if(existing.target==binding.target)return;
        if(existing.inputId!=inputId&&!(reserveLegacy&&existing.inputId.isEmpty()))continue;
        // The scoped CDJ assignment chord wins only while its modifier is
        // held. Its pad can still carry the normal hot-cue preset action.
        const bool cdjShortcut=existing.inputId==inputId&&existing.modifier
            &&existing.target.startsWith("midi:cdj-deck-");
        if((usesInput(existing.source)&&!cdjShortcut)
           ||(existing.modifier&&usesInput(*existing.modifier)))return;
        if(existing.lsb>=0&&usesInput({1,existing.source.channel,existing.lsb,0}))return;
    }
    candidate.bind(std::move(binding));
}
}
