#include "JogJournal.h"
namespace syzygy {
namespace {
bool numeric(const juce::var& v,double min,double max,bool integral=false){if(!eventNumber(v))return false;const double n=v;return std::isfinite(n)&&n>=min&&n<=max&&(!integral||n==std::floor(n));}
juce::String key(const juce::var& e){return e["loadPeer"].toString()+":"+juce::String(static_cast<juce::int64>(e["loadSeq"]));}
}
bool validJogFact(const juce::var& e){
    if(!e.isObject()||e["t"].toString()!="deck-jog"||!e["peer"].isString()||!validPeer(e["peer"].toString())||!e["loadPeer"].isString()||!validPeer(e["loadPeer"].toString()))return false;
    if(!numeric(e["deck"],0,3,true)||!numeric(e["seq"],1,9007199254740991.,true)||!numeric(e["loadSeq"],1,9007199254740991.,true)||!numeric(e["gesture"],1,static_cast<double>(e["seq"]),true))return false;
    if(e["peer"].toString()==e["loadPeer"].toString()&&static_cast<juce::int64>(e["gesture"])<=static_cast<juce::int64>(e["loadSeq"]))return false;
    for(const auto* f:{"at","startAt","posAt"})if(!eventNumber(e[f])||!std::isfinite(static_cast<double>(e[f])))return false;
    for(const auto* f:{"active","scratch","deadStop","playing"})if(!e[f].isBool())return false;
    return numeric(e["hand"],-64,64)&&(static_cast<bool>(e["active"])||static_cast<double>(e["hand"])==0)&&numeric(e["pos"],-86400,1e9)&&numeric(e["rate"],-8,8)&&static_cast<double>(e["rate"])!=0;
}
bool jogFitsLoad(const juce::var& l,const juce::var& e){return l.isObject()&&l["identity"].toString().isNotEmpty()&&static_cast<int>(l["deck"])==static_cast<int>(e["deck"])&&l["peer"].toString()==e["loadPeer"].toString()&&static_cast<juce::int64>(l["seq"])==static_cast<juce::int64>(e["loadSeq"]);}
JogJournal::Result JogJournal::ingest(const juce::var& e){
    if(!validJogFact(e))return Result::invalid;auto& d=decks[static_cast<size_t>(static_cast<int>(e["deck"]))];
    const auto known=d.loads.find(e["loadPeer"].toString());if(known!=d.loads.end()&&known->second>static_cast<juce::int64>(e["loadSeq"]))return Result::duplicate;
    const auto k=key(e);auto it=d.banks.find(k);if(it==d.banks.end()&&d.banks.size()>=8)return Result::invalid;
    const auto peer=e["peer"].toString();const auto* bank=it==d.banks.end()?nullptr:&it->second;
    if(bank){const auto old=bank->authors.find(peer);if(old!=bank->authors.end()){
        const auto& prior=old->second;if(static_cast<juce::int64>(e["seq"])<=static_cast<juce::int64>(prior["seq"]))return Result::duplicate;
        if(static_cast<juce::int64>(e["gesture"])<static_cast<juce::int64>(prior["gesture"]))return Result::duplicate;
        if(static_cast<juce::int64>(e["gesture"])==static_cast<juce::int64>(prior["gesture"])&&(e["startAt"]!=prior["startAt"]||e["scratch"]!=prior["scratch"]||!static_cast<bool>(prior["active"])&&static_cast<bool>(e["active"])))return Result::invalid;
    }else if(bank->authors.size()>=128||records>=1024)return Result::invalid;}else if(records>=1024)return Result::invalid;
    auto clean=object({});for(const auto* f:{"t","deck","loadPeer","loadSeq","peer","seq","gesture","at","startAt","active","scratch","hand","deadStop","pos","posAt","rate","playing"})clean.getDynamicObject()->setProperty(f,e[f]);
    auto& dest=d.banks[k];dest.peer=e["loadPeer"].toString();dest.seq=e["loadSeq"];if(!dest.authors.contains(peer))++records;dest.authors[peer]=clean;return Result::retained;
}
void JogJournal::observeLoad(const juce::var& e){
    if(!validDeckFact(e)||e["t"].toString()!="deck-load")return;auto& d=decks[static_cast<size_t>(static_cast<int>(e["deck"]))];const auto peer=e["peer"].toString();const juce::int64 seq=e["seq"];const auto old=d.loads.find(peer);if(old!=d.loads.end()&&old->second>=seq)return;if(old==d.loads.end()&&d.loads.size()>=128)return;d.loads[peer]=seq;
    for(auto it=d.banks.begin();it!=d.banks.end();)if(it->second.peer==peer&&it->second.seq<seq){records-=it->second.authors.size();it=d.banks.erase(it);}else ++it;
}
juce::var JogJournal::winner(const juce::var& load,const juce::var& transport)const{
    if(!load.isObject())return {};const int deck=load["deck"];if(deck<0||deck>=4)return {};const auto& banks=decks[static_cast<size_t>(deck)].banks;const auto it=banks.find(load["peer"].toString()+":"+juce::String(static_cast<juce::int64>(load["seq"])));if(it==banks.end())return {};
    juce::var result;for(const auto& [peer,e]:it->second.authors){if(!jogFitsLoad(load,e)||transport.isObject()&&!newer(eventStamp(transport),EventStamp{peer,static_cast<juce::int64>(e["gesture"]),static_cast<double>(e["startAt"])}))continue;
        if(result.isVoid()||static_cast<double>(e["startAt"])>static_cast<double>(result["startAt"])||(e["startAt"]==result["startAt"]&&peer>result["peer"].toString()))result=e;
    }return result;
}
juce::Array<juce::var> JogJournal::snapshot()const{juce::Array<juce::var> rows;for(const auto& d:decks)for(const auto& [k,b]:d.banks)for(const auto& [peer,e]:b.authors)rows.add(e.clone());return rows;}
void JogJournal::clear(){for(auto& d:decks){d.loads.clear();d.banks.clear();}records=0;}
}
