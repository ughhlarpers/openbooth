#pragma once
#include "SessionClock.h"
#include "FxControls.h"
#include "QuantizationSetting.h"
#include <map>
#include <optional>
namespace syzygy {
struct EventStamp{juce::String peer;juce::int64 seq=0;double at=0;};
inline EventStamp eventStamp(const juce::var& event){return {event["peer"].toString(),static_cast<juce::int64>(event["seq"]),static_cast<double>(event["at"])};}
inline bool newer(const std::optional<EventStamp>& previous,const EventStamp& next){return !previous||(next.peer==previous->peer?next.seq>previous->seq:next.at!=previous->at?next.at>previous->at:next.peer>previous->peer);}
inline bool validPeer(const juce::String& peer){return peer.length()>=4&&peer.length()<=16&&peer.containsOnly("abcdefghijklmnopqrstuvwxyz0123456789");}
inline bool mixerControlPath(const juce::String& path){if(path.length()<5||!path.startsWith("ch")||path[2]<'0'||path[2]>'3'||path[3]!='.')return false;const auto field=path.substring(4);return field=="trim"||field=="eqHi"||field=="eqMidHi"||field=="eqLo"||field=="color"||field=="fader";}
inline constexpr int sharedControlAuthorLimit=128;
inline constexpr int sharedControlFactLimit=(4*6+4+5+4+4+6+static_cast<int>(fxControlPaths.size()+colorControlPaths.size()))*sharedControlAuthorLimit;
inline bool crossfaderControlPath(const juce::String& path) {
    return path=="xf.pos"||path=="xf.curve"||
        (path.length()==12&&path.startsWith("ch")&&path[2]>='0'&&path[2]<='3'&&path.substring(3)==".xfassign");
}
// Persistent deck switches are shared independently of the loaded track.
inline bool jogModePath(const juce::String& path){return path.length()==13&&path.startsWith("deck")&&path[4]>='0'&&path[4]<='3'&&path.substring(5)==".jogMode";}
inline bool masterTempoPath(const juce::String& path){return path.length()==17&&path.startsWith("deck")&&path[4]>='0'&&path[4]<='3'&&path.substring(5)==".masterTempo";}
inline bool syncControlPath(const juce::String& path){return path=="session.masterDeck"||(path.length()==12&&path.startsWith("deck")&&path[4]>='0'&&path[4]<='3'&&path.substring(5)==".syncOn");}
inline bool quantizationControlPath(const juce::String& path){return path.length()==14&&path.startsWith("deck")&&path[4]>='0'&&path[4]<='3'&&path.substring(5)==".quantize";}
inline bool instantControlPath(const juce::String& path){return jogModePath(path)||masterTempoPath(path)||syncControlPath(path)||quantizationControlPath(path)||fxControlPath(path)||colorControlPath(path)||crossfaderControlPath(path);}
inline bool sharedControlPath(const juce::String& path){return mixerControlPath(path)||instantControlPath(path);}
inline bool eventNumber(const juce::var& value){return value.isInt()||value.isInt64()||value.isDouble();}
inline bool validSharedControlValue(const juce::String& path,double value){
    if(!std::isfinite(value))return false;
    if(crossfaderControlPath(path))return path=="xf.pos"?(value>=0&&value<=1):(value>=0&&value<=2&&std::floor(value)==value);
    if(quantizationControlPath(path))return QuantizationSetting::valid(value);
    if(path=="session.masterDeck")return value>=0&&value<=3&&std::floor(value)==value;
    if(jogModePath(path)||masterTempoPath(path)||syncControlPath(path))return value==0||value==1;
    if(fxControlPath(path))return validFxValue(path,value);
    if(colorControlPath(path))return validColorValue(path,value);
    return mixerControlPath(path)&&value>=0&&value<=1;
}
inline bool validControl(const juce::var& event){
    if(!event.isObject()||event["t"].toString()!="control"||!event["peer"].isString()||!event["path"].isString()||!sharedControlPath(event["path"].toString()))return false;
    for(const auto* field:{"seq","at","value","ramp"})if(!eventNumber(event[field]))return false;
    const auto path=event["path"].toString();const double seq=event["seq"],at=event["at"],value=event["value"],ramp=event["ramp"];
    return validPeer(event["peer"].toString())&&std::isfinite(seq)&&seq>=1&&seq<=9007199254740991.&&std::floor(seq)==seq&&std::isfinite(at)&&validSharedControlValue(path,value)&&std::isfinite(ramp)&&ramp>=0&&ramp<=1000&&(!instantControlPath(path)||ramp==0);
}
class ControlJournal {
    // First retain each author's greatest sequence. Then resolve competing
    // authors by session time / peer ID. Comparing only the current winner can
    // cycle when an author's clock steps backwards; retaining candidates makes
    // snapshot/replay merging independent of delivery order.
    std::map<juce::String,std::map<juce::String,juce::var>> facts;
    std::map<juce::String,juce::var> winners;
public:
    enum class Result{invalid,duplicate,retained,changed};
    Result ingest(const juce::var& event,bool repairSameStamp=false);
    juce::var winner(const juce::String& path)const{const auto it=winners.find(path);return it==winners.end()?juce::var{}:it->second;}
    enum class SnapshotScope { all, legacy, jogModes };
    juce::Array<juce::var> snapshot(SnapshotScope scope=SnapshotScope::all,bool includeCrossfader=true)const{
        juce::Array<juce::var> rows;
        for(const auto& [path,authors]:facts){
            if(!includeCrossfader&&crossfaderControlPath(path))continue;
            if(scope!=SnapshotScope::all && (scope==SnapshotScope::jogModes)!=jogModePath(path))continue;
            for(const auto& [peer,event]:authors)rows.add(event.clone());
        }
        return rows;
    }
    juce::Array<juce::var> current()const{juce::Array<juce::var> all;for(const auto& [path,event]:winners)all.add(event.clone());return all;}
    void clear(){facts.clear();winners.clear();}
};
}
