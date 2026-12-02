#include "FollowJournal.h"
namespace syzygy {
namespace {
bool finite(const juce::var& v,double lo,double hi){return eventNumber(v)&&std::isfinite(static_cast<double>(v))&&static_cast<double>(v)>=lo&&static_cast<double>(v)<=hi;}
bool integer(const juce::var& v,double lo,double hi){return finite(v,lo,hi)&&std::floor(static_cast<double>(v))==static_cast<double>(v);}
juce::String bankKey(const juce::var& f){return f["loadPeer"].toString()+":"+juce::String(static_cast<juce::int64>(f["loadSeq"]));}
}
bool validFollowFact(const juce::var& f){
    if(!f.isObject()||f["t"].toString()!="deck-follow"||!integer(f["deck"],0,3)||!f["peer"].isString()||!validPeer(f["peer"].toString())||!integer(f["seq"],1,9007199254740991.)||!finite(f["at"],-1e15,1e15))return false;
    for(const auto* key:{"loadPeer","sourceLoadPeer"})if(!f[key].isString()||!validPeer(f[key].toString()))return false;
    for(const auto* key:{"loadSeq","sourceLoadSeq"})if(!integer(f[key],1,9007199254740991.))return false;
    if(!integer(f["sourceDeck"],0,3)||f["sourceDeck"]==f["deck"]||!finite(f["rate"],-8,8)||static_cast<double>(f["rate"])==0)return false;
    for(const auto* key:{"loadPeer","sourceLoadPeer"}){const auto seq=juce::String(key)=="loadPeer"?"loadSeq":"sourceLoadSeq";if(f[key].toString()==f["peer"].toString()&&static_cast<juce::int64>(f["seq"])<=static_cast<juce::int64>(f[seq]))return false;}
    const auto c=f["change"];return c.isObject()&&finite(c["at"],-1e15,1e15)&&finite(c["from"],-8,8)&&finite(c["to"],-8,8);
}
bool followFitsLoad(const juce::var& load,const juce::var& fact){return load.isObject()&&!load["identity"].toString().isEmpty()&&load["deck"]==fact["deck"]&&load["peer"].toString()==fact["loadPeer"].toString()&&static_cast<juce::int64>(load["seq"])==static_cast<juce::int64>(fact["loadSeq"]);}
void FollowJournal::observeLoad(const juce::var& load){if(!validDeckFact(load)||load["t"].toString()!="deck-load")return;auto& d=decks[static_cast<size_t>(static_cast<int>(load["deck"]))];const auto peer=load["peer"].toString();const auto seq=static_cast<juce::int64>(load["seq"]);const auto known=d.known.find(peer);if(known!=d.known.end()&&seq<=known->second||known==d.known.end()&&d.known.size()>=128)return;d.known[peer]=seq;for(auto it=d.banks.begin();it!=d.banks.end();)if(it->second.peer==peer&&it->second.seq<seq){count-=it->second.authors.size();it=d.banks.erase(it);}else ++it;}
FollowJournal::Result FollowJournal::ingest(const juce::var& f){
    if(!validFollowFact(f))return Result::invalid;auto& d=decks[static_cast<size_t>(static_cast<int>(f["deck"]))];const auto peer=f["loadPeer"].toString();const auto seq=static_cast<juce::int64>(f["loadSeq"]);const auto known=d.known.find(peer);if(known!=d.known.end()&&seq<known->second)return Result::duplicate;
    auto it=d.banks.find(bankKey(f));if(it==d.banks.end()){if(d.banks.size()>=8||count>=1024)return Result::full;it=d.banks.emplace(bankKey(f),Bank{peer,seq,{}}).first;}auto& authors=it->second.authors;const auto author=f["peer"].toString();const auto old=authors.find(author);if(old!=authors.end()&&static_cast<juce::int64>(f["seq"])<=static_cast<juce::int64>(old->second["seq"]))return Result::duplicate;if(old==authors.end()){if(authors.size()>=128||count>=1024)return Result::full;++count;}
    const auto c=f["change"];auto retained=object({{"t","deck-follow"},{"peer",f["peer"]},{"seq",f["seq"]},{"at",f["at"]},{"deck",f["deck"]},{"loadPeer",f["loadPeer"]},{"loadSeq",f["loadSeq"]},{"sourceDeck",f["sourceDeck"]},{"sourceLoadPeer",f["sourceLoadPeer"]},{"sourceLoadSeq",f["sourceLoadSeq"]},{"rate",f["rate"]},{"change",object({{"at",c["at"]},{"from",c["from"]},{"to",c["to"]}})}});
    authors[author]=retained;return Result::retained;
}
juce::var FollowJournal::winner(const juce::var& load,const std::function<bool(const juce::var&)>& usable)const{
    if(!load.isObject()||load["identity"].toString().isEmpty()||!integer(load["deck"],0,3))return {};
    const auto& d=decks[static_cast<size_t>(static_cast<int>(load["deck"]))];const auto it=d.banks.find(load["peer"].toString()+":"+juce::String(static_cast<juce::int64>(load["seq"])));if(it==d.banks.end())return {};
    juce::var result;for(const auto& [peer,f]:it->second.authors)if(followFitsLoad(load,f)&&(!usable||usable(f))&&(result.isVoid()||static_cast<double>(f["at"])>static_cast<double>(result["at"])||f["at"]==result["at"]&&f["peer"].toString()>result["peer"].toString()))result=f;
    return result;
}
juce::Array<juce::var> FollowJournal::snapshot()const{juce::Array<juce::var> rows;for(const auto& d:decks)for(const auto& [key,bank]:d.banks)for(const auto& [author,f]:bank.authors)rows.add(f.clone());return rows;}
}
