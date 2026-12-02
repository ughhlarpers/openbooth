#include "GridJournal.h"
namespace syzygy {
namespace {
bool finite(const juce::var& v,double lo,double hi){return eventNumber(v)&&std::isfinite(static_cast<double>(v))&&static_cast<double>(v)>=lo&&static_cast<double>(v)<=hi;}
bool integer(const juce::var& v,double lo,double hi){return finite(v,lo,hi)&&std::floor(static_cast<double>(v))==static_cast<double>(v);}
juce::String bankKey(const juce::var& f){return f["loadPeer"].toString()+":"+juce::String(static_cast<juce::int64>(f["loadSeq"]));}
}
bool validGridPatch(const juce::var& p){return p.isObject()&&finite(p["bpm"],0,400)&&(static_cast<double>(p["bpm"])==0||static_cast<double>(p["bpm"])>=20)&&finite(p["origin"],-86400,172800)&&p["variable"].isBool()&&(!static_cast<bool>(p["variable"])||static_cast<double>(p["bpm"])>0);}
bool validGridFact(const juce::var& f){return f.isObject()&&f["t"].toString()=="grid-edit"&&f["peer"].isString()&&validPeer(f["peer"].toString())&&f["loadPeer"].isString()&&validPeer(f["loadPeer"].toString())&&integer(f["deck"],0,3)&&integer(f["seq"],1,9007199254740991.)&&integer(f["loadSeq"],1,9007199254740991.)&&finite(f["at"],-1e15,1e15)&&(f["peer"].toString()!=f["loadPeer"].toString()||static_cast<juce::int64>(f["seq"])>static_cast<juce::int64>(f["loadSeq"]))&&validGridPatch(f["grid"]);}
bool gridFitsLoad(const juce::var& load,const juce::var& f){return load.isObject()&&load["identity"].toString().isNotEmpty()&&load["deck"]==f["deck"]&&load["peer"].toString()==f["loadPeer"].toString()&&static_cast<juce::int64>(load["seq"])==static_cast<juce::int64>(f["loadSeq"]);}
void GridJournal::observeLoad(const juce::var& load){if(!validDeckFact(load)||load["t"].toString()!="deck-load")return;auto& d=decks[static_cast<size_t>(static_cast<int>(load["deck"]))];const auto peer=load["peer"].toString();const auto seq=static_cast<juce::int64>(load["seq"]);const auto known=d.known.find(peer);if(known!=d.known.end()&&seq<=known->second||known==d.known.end()&&d.known.size()>=128)return;d.known[peer]=seq;for(auto it=d.banks.begin();it!=d.banks.end();)if(it->second.peer==peer&&it->second.seq<seq){count-=it->second.authors.size();it=d.banks.erase(it);}else ++it;}
GridJournal::Result GridJournal::ingest(const juce::var& f){
    if(!validGridFact(f))return Result::invalid;auto& d=decks[static_cast<size_t>(static_cast<int>(f["deck"]))];const auto peer=f["loadPeer"].toString();const auto seq=static_cast<juce::int64>(f["loadSeq"]);const auto known=d.known.find(peer);if(known!=d.known.end()&&seq<known->second)return Result::duplicate;
    auto it=d.banks.find(bankKey(f));if(it==d.banks.end()){if(d.banks.size()>=8||count>=1024)return Result::full;it=d.banks.emplace(bankKey(f),Bank{peer,seq,{}}).first;}auto& authors=it->second.authors;const auto author=f["peer"].toString();const auto old=authors.find(author);if(old!=authors.end()&&static_cast<juce::int64>(f["seq"])<=static_cast<juce::int64>(old->second["seq"]))return Result::duplicate;if(old==authors.end()){if(authors.size()>=128||count>=1024)return Result::full;++count;}
    const auto g=f["grid"];const auto patch=object({{"bpm",g["bpm"]},{"origin",g["origin"]},{"variable",g["variable"]}});
    authors[author]=object({{"t","grid-edit"},{"peer",f["peer"]},{"seq",f["seq"]},{"at",f["at"]},{"deck",f["deck"]},{"loadPeer",f["loadPeer"]},{"loadSeq",f["loadSeq"]},{"grid",patch}});return Result::retained;
}
juce::var GridJournal::winner(const juce::var& load,bool variableAvailable)const{
    if(!load.isObject()||load["identity"].toString().isEmpty()||!integer(load["deck"],0,3))return {};const auto& d=decks[static_cast<size_t>(static_cast<int>(load["deck"]))];const auto it=d.banks.find(load["peer"].toString()+":"+juce::String(static_cast<juce::int64>(load["seq"])));if(it==d.banks.end())return {};auto stamp=eventStamp(load);juce::var result;
    const auto usable=[&](const juce::var& f){return gridFitsLoad(load,f)&&(variableAvailable||!static_cast<bool>(f["grid"]["variable"]));};const auto own=it->second.authors.find(stamp.peer);if(own!=it->second.authors.end()&&usable(own->second)){result=own->second;stamp=eventStamp(result);}for(const auto& [author,f]:it->second.authors){if(author==load["peer"].toString()||!usable(f))continue;const auto next=eventStamp(f);if(next.at>stamp.at||next.at==stamp.at&&next.peer>stamp.peer){result=f;stamp=next;}}return result;
}
juce::Array<juce::var> GridJournal::snapshot()const{juce::Array<juce::var> rows;for(const auto& d:decks)for(const auto& [key,bank]:d.banks)for(const auto& [author,f]:bank.authors)rows.add(f.clone());return rows;}
}
