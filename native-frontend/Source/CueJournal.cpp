#include "CueJournal.h"
namespace syzygy {
namespace {
bool number(const juce::var& v,double low,double high){return eventNumber(v)&&std::isfinite(static_cast<double>(v))&&static_cast<double>(v)>=low&&static_cast<double>(v)<=high;}
bool integer(const juce::var& v,double low,double high){return number(v,low,high)&&std::floor(static_cast<double>(v))==static_cast<double>(v);}
juce::String key(const juce::var& v){return v["loadPeer"].toString()+":"+juce::String(static_cast<juce::int64>(v["loadSeq"]));}
juce::var retain(const juce::var& fact){
    auto result=object({{"t","cue-edit"},{"deck",fact["deck"]},{"slot",fact["slot"]},{"loadPeer",fact["loadPeer"]},{"loadSeq",fact["loadSeq"]},{"peer",fact["peer"]},{"seq",fact["seq"]},{"at",fact["at"]},{"cue",juce::var{}}});
    const auto c=fact["cue"];if(c.isObject()){
        auto cue=object({{"timeSec",c["timeSec"]}});
        if(static_cast<int>(fact["slot"])!=-1){
            cue.getDynamicObject()->setProperty("comment",c["comment"]);
            cue.getDynamicObject()->setProperty("color",object({{"r",c["color"]["r"]},{"g",c["color"]["g"]},{"b",c["color"]["b"]}}));
            if(!c["loopTimeSec"].isVoid())cue.getDynamicObject()->setProperty("loopTimeSec",c["loopTimeSec"]);
        }
        result.getDynamicObject()->setProperty("cue",cue);
    }return result;
}
}
bool validCueFact(const juce::var& f){
    if(!f.isObject()||f["t"].toString()!="cue-edit"||!f["peer"].isString()||!validPeer(f["peer"].toString())||!f["loadPeer"].isString()||!validPeer(f["loadPeer"].toString())||!integer(f["deck"],0,3)||!integer(f["slot"],-1,11)||!integer(f["seq"],1,9007199254740991.)||!integer(f["loadSeq"],1,9007199254740991.)||!eventNumber(f["at"])||!std::isfinite(static_cast<double>(f["at"]))||!f.hasProperty("cue"))return false;
    if(f["peer"].toString()==f["loadPeer"].toString()&&static_cast<juce::int64>(f["seq"])<=static_cast<juce::int64>(f["loadSeq"]))return false;
    if(static_cast<int>(f["slot"])>=8&&f["peer"]!=f["loadPeer"])return false;
    const auto c=f["cue"];if(static_cast<int>(f["slot"])==-1)return c.isObject()&&number(c["timeSec"],0,86400);if(c.isVoid())return true;
    if(!c.isObject()||!number(c["timeSec"],0,86400)||!c["comment"].isString()||c["comment"].toString().length()>512||!c["color"].isObject())return false;
    for(const auto* field:{"r","g","b"})if(!integer(c["color"][field],0,255))return false;
    return c["loopTimeSec"].isVoid()||(number(c["loopTimeSec"],0,86400)&&static_cast<double>(c["loopTimeSec"])>static_cast<double>(c["timeSec"]));
}
bool cueFitsLoad(const juce::var& load,const juce::var& fact){
    if(!load.isObject()||load["identity"].toString().isEmpty()||load["deck"]!=fact["deck"]||load["peer"].toString()!=fact["loadPeer"].toString()||static_cast<juce::int64>(load["seq"])!=static_cast<juce::int64>(fact["loadSeq"]))return false;
    const auto c=fact["cue"];return c.isVoid()||(static_cast<double>(c["timeSec"])<=static_cast<double>(load["duration"])&&(static_cast<int>(fact["slot"])==-1||c["loopTimeSec"].isVoid()||static_cast<double>(c["loopTimeSec"])<=static_cast<double>(load["duration"])));
}
void CueJournal::observeLoad(const juce::var& load){
    if(!validDeckFact(load)||load["t"].toString()!="deck-load")return;
    auto& d=decks[static_cast<size_t>(static_cast<int>(load["deck"]))];const auto peer=load["peer"].toString();const auto seq=static_cast<juce::int64>(load["seq"]);
    auto found=d.knownLoads.find(peer);if(found!=d.knownLoads.end()&&seq<=found->second)return;
    if(found==d.knownLoads.end()&&d.knownLoads.size()>=128)return;d.knownLoads[peer]=seq;++d.version;
    // Superseded generations cannot win the deck-load journal again. Keep edits
    // arriving before a future load, but release all earlier banks for its author.
    for(auto it=d.banks.begin();it!=d.banks.end();){if(it->second.loadPeer==peer&&it->second.loadSeq<seq){for(const auto& slot:it->second.slots)factCount-=slot.size();it=d.banks.erase(it);}else ++it;}
}
CueJournal::Result CueJournal::ingest(const juce::var& f){
    if(!validCueFact(f))return Result::invalid;auto& d=decks[static_cast<size_t>(static_cast<int>(f["deck"]))];const auto loadPeer=f["loadPeer"].toString();const auto loadSeq=static_cast<juce::int64>(f["loadSeq"]);
    const auto known=d.knownLoads.find(loadPeer);if(known!=d.knownLoads.end()&&loadSeq<known->second)return Result::duplicate;
    const auto id=key(f);auto bank=d.banks.find(id);if(bank==d.banks.end()){if(d.banks.size()>=8||factCount>=1024)return Result::full;bank=d.banks.emplace(id,Bank{loadPeer,loadSeq,{}}).first;}
    auto& slot=bank->second.slots[static_cast<size_t>(static_cast<int>(f["slot"])+1)];const auto stamp=eventStamp(f);const auto old=slot.find(stamp.peer);
    if(old!=slot.end()&&stamp.seq<=eventStamp(old->second).seq)return Result::duplicate;
    if(old==slot.end()){if(slot.size()>=128||factCount>=1024)return Result::full;++factCount;}
    slot[stamp.peer]=retain(f);++d.version;return Result::retained;
}
juce::var CueJournal::winner(const juce::var& load,int index)const{
    if(!load.isObject()||load["identity"].toString().isEmpty()||index< -1||index>11)return {};
    const int deck=load["deck"];if(deck<0||deck>3)return {};const auto& d=decks[static_cast<size_t>(deck)];const auto bank=d.banks.find(load["peer"].toString()+":"+juce::String(static_cast<juce::int64>(load["seq"])));if(bank==d.banks.end())return {};
    const auto& slot=bank->second.slots[static_cast<size_t>(index+1)];auto stamp=eventStamp(load);juce::var result;
    // Seed is the load author's initial version. An own newer sequence replaces
    // it even after a backwards clock step, before competing authors are ordered.
    const auto own=slot.find(stamp.peer);if(own!=slot.end()&&cueFitsLoad(load,own->second)){result=own->second;stamp=eventStamp(result);}
    for(const auto& [author,event]:slot){if(author==load["peer"].toString()||!cueFitsLoad(load,event))continue;const auto candidate=eventStamp(event);if(candidate.at>stamp.at||(candidate.at==stamp.at&&candidate.peer>stamp.peer)){result=event;stamp=candidate;}}
    return result;
}
juce::Array<juce::var> CueJournal::snapshot()const{juce::Array<juce::var> result;for(const auto& d:decks)for(const auto& [id,bank]:d.banks)for(const auto& slot:bank.slots)for(const auto& [author,event]:slot)result.add(event.clone());return result;}
}
