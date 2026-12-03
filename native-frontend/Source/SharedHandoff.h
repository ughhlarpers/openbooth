#pragma once
#include "ControlJournal.h"
#include "MusicalGrid.h"
#include <array>

namespace syzygy {
inline const juce::StringArray sectionKinds{"Intro","Break","Build","Drop","Outro","Custom"};
inline constexpr int handoffSectionLimit=64;
inline constexpr int handoffFileLimit=65536;
inline constexpr double handoffLifetimeMs=4000;

inline bool handoffInteger(const juce::var& value,double low,double high) {
    if(!eventNumber(value))return false;
    const auto number=static_cast<double>(value);
    return std::isfinite(number)&&number>=low&&number<=high&&number==std::floor(number);
}
inline bool handoffId(const juce::var& value,int length) {
    return value.isString()&&value.toString().length()==length&&value.toString().containsOnly("0123456789abcdef");
}
struct HandoffSection {
    juce::String id,label;
    int kind=0;
    juce::int64 start=0,end=0;

    juce::String name()const{return kind==5?label:sectionKinds[kind];}
    juce::var encode()const{return object({{"id",id},{"kind",kind},{"label",label},{"start",start},{"end",end}});}
    static std::optional<HandoffSection> decode(const juce::var& value,juce::int64 frames) {
        if(!value.isObject()||!handoffId(value["id"],32)||!handoffInteger(value["kind"],0,5)
           ||!value["label"].isString()||value["label"].toString().length()>48
           ||!handoffInteger(value["start"],0,static_cast<double>(frames-1))
           ||!handoffInteger(value["end"],1,static_cast<double>(frames))
           ||static_cast<juce::int64>(value["start"])>=static_cast<juce::int64>(value["end"]))return {};
        HandoffSection section{value["id"].toString(),value["label"].toString(),value["kind"],value["start"],value["end"]};
        if(section.kind==5&&(section.label.trim().isEmpty()||section.label.containsAnyOf("\r\n\t")))return {};
        if(section.kind!=5&&!section.label.isEmpty())return {};
        return section;
    }
};
struct HandoffTrack {
    juce::String identity;
    juce::int64 frames=0;
    int rate=0;
    bool gridConfirmed=false;
    std::vector<HandoffSection> sections;

    juce::var encode()const {
        juce::Array<juce::var> rows;
        for(const auto& section:sections)rows.add(section.encode());
        return object({{"version",1},{"identity",identity},{"frames",frames},{"rate",rate},
                       {"gridConfirmed",gridConfirmed},{"sections",rows}});
    }
    static std::optional<HandoffTrack> decode(const juce::var& value) {
        if(!value.isObject()||!handoffInteger(value["version"],1,1)||!handoffId(value["identity"],64)
           ||!handoffInteger(value["frames"],1,100000000)||!handoffInteger(value["rate"],8000,384000)
           ||!value["gridConfirmed"].isBool())return {};
        const auto* array=value["sections"].getArray();
        if(!array||array->size()>handoffSectionLimit)return {};
        HandoffTrack track{value["identity"].toString(),value["frames"],value["rate"],value["gridConfirmed"],{}};
        for(const auto& item:*array){
            auto section=HandoffSection::decode(item,track.frames);
            if(!section||(!track.sections.empty()&&section->start<track.sections.back().end)
               ||track.find(section->id))return {};
            track.sections.push_back(std::move(*section));
        }
        return track;
    }
    const HandoffSection* find(const juce::String& id)const {
        for(const auto& section:sections)if(section.id==id)return &section;
        return nullptr;
    }
    std::pair<const HandoffSection*,const HandoffSection*> surrounding(double sample)const {
        const HandoffSection* current=nullptr;
        for(const auto& section:sections){
            if(section.start>sample)return {current,&section};
            if(sample<section.end)current=&section;
        }
        return {current,nullptr};
    }
};
inline std::optional<double> handoffBeat(const Grid& grid,double seconds) {
    if(!std::isfinite(seconds)||!std::isfinite(grid.bpm)||grid.bpm<=0||!std::isfinite(grid.origin))return {};
    if(grid.variable&&(grid.beats.size()<2||seconds<grid.beats.front()||seconds>grid.beats.back()))return {};
    const auto beat=grid.beatAt(seconds);
    return std::isfinite(beat)?std::optional<double>(beat):std::nullopt;
}
inline std::optional<double> handoffDownbeat(const Grid& grid,juce::int64 sample,int rate) {
    if(rate<=0)return {};
    const double seconds=static_cast<double>(sample)/rate;
    const auto beat=handoffBeat(grid,seconds);
    if(!beat)return {};
    const double bar=std::round(*beat/4)*4;
    if(grid.variable&&(bar<0||bar>=static_cast<double>(grid.beats.size())))return {};
    const double time=grid.timeAt(bar);
    if(!std::isfinite(time)||time<0||std::abs(time-seconds)>.035)return {};
    return time;
}

inline bool validHandoffPacket(const juce::var& p) {
    if(!p.isObject()||p["t"].toString()!="handoff-state"||!handoffInteger(p["version"],1,1)
       ||!p["peer"].isString()||!validPeer(p["peer"].toString())
       ||!handoffInteger(p["seq"],1,9007199254740991.)
       ||!handoffInteger(p["deck"],0,3)||!handoffInteger(p["loadSeq"],1,9007199254740991.)
       ||!eventNumber(p["at"])||!std::isfinite(static_cast<double>(p["at"]))
       ||!eventNumber(p["expires"])||!std::isfinite(static_cast<double>(p["expires"]))
       ||!p["ready"].isBool()||!p["armed"].isBool())return false;
    const double lifetime=static_cast<double>(p["expires"])-static_cast<double>(p["at"]);
    if(lifetime<=0||lifetime>handoffLifetimeMs)return false;
    const auto track=HandoffTrack::decode(p["track"]);
    if(!track)return false;
    if(!p["entry"].isVoid()&&(!handoffId(p["entry"],32)||!track->find(p["entry"].toString())))return false;
    if(static_cast<bool>(p["ready"])&&p["entry"].isVoid())return false;
    const double bpm=p["bpm"];
    if(!eventNumber(p["bpm"])||!std::isfinite(bpm)||bpm<0||bpm>500)return false;
    return handoffInteger(p["downbeat"],-static_cast<double>(track->frames),static_cast<double>(track->frames));
}
inline bool acceptHandoffPacket(juce::var& stored,const juce::var& packet,const juce::var& load,
                                const juce::String& author,double now,double horizon){
    if(packet["peer"].toString()!=author||!validHandoffPacket(packet)||
       load["peer"].toString()!=author||load["seq"]!=packet["loadSeq"]||load["identity"]!=packet["track"]["identity"]||
       static_cast<double>(packet["expires"])<=now||static_cast<double>(packet["at"])>now+horizon)return false;
    if(stored["peer"]==packet["peer"]&&stored["loadSeq"]==packet["loadSeq"]&&
       static_cast<juce::int64>(stored["seq"])>=static_cast<juce::int64>(packet["seq"]))return false;
    stored=packet.clone();
    return true;
}
}
