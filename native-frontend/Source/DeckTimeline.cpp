#include "DeckTimeline.h"
#include <set>
namespace syzygy {
namespace {
bool integer(const juce::var& v,double low,double high){if(!eventNumber(v))return false;const double n=v;return std::isfinite(n)&&n>=low&&n<=high&&std::floor(n)==n;}
bool number(const juce::var& v,double low,double high){if(!eventNumber(v))return false;const double n=v;return std::isfinite(n)&&n>=low&&n<=high;}
bool retirementTarget(const juce::var& peer,const juce::var& through,const juce::var& event){return peer.isString()&&validPeer(peer.toString())&&integer(through,1,9007199254740991.)&&(peer!=event["peer"]||static_cast<juce::int64>(through)<static_cast<juce::int64>(event["seq"]));}
juce::String bankKey(const juce::var& e){return e["loadPeer"].toString()+":"+juce::String(static_cast<juce::int64>(e["loadSeq"]));}
bool laterAuthor(const juce::var& a,const juce::var& b){if(b.isVoid())return true;const auto x=eventStamp(a),y=eventStamp(b);return x.at>y.at||(x.at==y.at&&x.peer>y.peer);}
bool sameStamp(const juce::var& a,const juce::var& b){if(a.isVoid()||b.isVoid())return a.isVoid()&&b.isVoid();const auto x=eventStamp(a),y=eventStamp(b);return x.peer==y.peer&&x.seq==y.seq&&x.at==y.at;}
bool placementValid(const juce::var& v){
    if(!v.isObject()||!number(v["pos"],0,86400)||!number(v["rate"],-8,8)||static_cast<double>(v["rate"])==0||!v["playing"].isBool())return false;
    for(const auto* field:{"launch","seamless","ramp"})if(!v[field].isVoid()&&!v[field].isBool())return false;return true;
}
juce::var retainFields(const juce::var& e){
    auto r=object({{"t",e["t"]},{"peer",e["peer"]},{"seq",e["seq"]},{"at",e["at"]},{"deck",e["deck"]}});
    const auto copy=[&](const char* n){r.getDynamicObject()->setProperty(n,e[n]);};const auto type=e["t"].toString();
    if(type=="deck-load"){copy("identity");copy("duration");r.getDynamicObject()->setProperty("analysisHash",e["analysisHash"].toString());}
    else {copy("loadPeer");copy("loadSeq");if(type=="deck-retire"){copy("cancelPeer");copy("through");return r;}if(e["retireTargets"].isArray())r.getDynamicObject()->setProperty("retireTargets",e["retireTargets"].clone());if(type=="deck-loop"){
        for(const auto* n:{"active","hasLoop","start","end","beats","pending"})copy(n);
        const auto& p=e["placement"];juce::var landing;
        if(p.isObject()){landing=object({{"pos",p["pos"]},{"rate",p["rate"]},{"playing",p["playing"]}});for(const auto* field:{"launch","seamless","ramp"})if(p[field].isBool())landing.getDynamicObject()->setProperty(field,p[field]);}
        r.getDynamicObject()->setProperty("placement",landing);
    }else for(const auto* n:{"pos","rate","playing","launch","seamless","ramp"})copy(n);
        if(type=="deck-transport"&&!e["slide"].isVoid())copy("slide");}return r;
}
}
juce::var defaultLoopState(double beats){return object({{"active",false},{"hasLoop",false},{"start",0.},{"end",0.},{"beats",beats},{"pending",juce::var{}}});}
bool validLoopState(const juce::var& v){
    if(!v.isObject()||!v["active"].isBool()||!v["hasLoop"].isBool()||!number(v["start"],0,86400)||!number(v["end"],0,86400)||!number(v["beats"],1e-6,1e6))return false;
    const bool defined=v["hasLoop"];const double start=v["start"],end=v["end"];
    if(defined?end<=start:(start!=0||end!=0||static_cast<bool>(v["active"])))return false;
    return v["pending"].isVoid()||number(v["pending"],0,86400);
}
double foldLoopPosition(double pos,double rate,const juce::var& state){
    if(!std::isfinite(pos)||!validLoopState(state)||!static_cast<bool>(state["active"]))return pos;
    const double start=state["start"],end=state["end"],length=end-start;
    if((rate>=0&&pos<end)||(rate<0&&pos>=start))return pos;
    double rest=std::fmod(pos-start,length);if(rest<0)rest+=length;return start+rest;
}
bool validDeckFact(const juce::var& e){
    if(!e.isObject()||!e["peer"].isString()||!validPeer(e["peer"].toString())||!integer(e["seq"],1,9007199254740991.)||!integer(e["deck"],0,3)||!eventNumber(e["at"])||!std::isfinite(static_cast<double>(e["at"])))return false;
    const auto type=e["t"].toString();
    if(type=="deck-load"){
        if(!e["identity"].isString())return false;const auto identity=e["identity"].toString();const auto& analysis=e["analysisHash"];
        if(!analysis.isVoid()&&(!analysis.isString()||(analysis.toString().isNotEmpty()&&(analysis.toString().length()!=64||!analysis.toString().containsOnly("0123456789abcdef")))))return false;
        if(identity.isEmpty()&&analysis.toString().isNotEmpty())return false;
        return identity.isEmpty()?number(e["duration"],0,0):(identity.length()==64&&identity.containsOnly("0123456789abcdef")&&number(e["duration"],.001,86400));
    }
    if((type!="deck-transport"&&type!="deck-loop"&&type!="deck-retire")||!e["loadPeer"].isString()||!validPeer(e["loadPeer"].toString())||!integer(e["loadSeq"],1,9007199254740991.))return false;
    if(e["peer"].toString()==e["loadPeer"].toString()&&static_cast<juce::int64>(e["seq"])<=static_cast<juce::int64>(e["loadSeq"]))return false;
    if(type=="deck-retire")return retirementTarget(e["cancelPeer"],e["through"],e);
    if(!e["retireTargets"].isVoid()){
        const auto* targets=e["retireTargets"].getArray();if(!targets||targets->size()>128)return false;std::set<juce::String> authors;
        for(const auto& target:*targets)if(!retirementTarget(target["peer"],target["through"],e)||!authors.insert(target["peer"].toString()).second)return false;
    }
    if(!e["retiredThrough"].isVoid()&&!integer(e["retiredThrough"],0,static_cast<double>(e["seq"])-1))return false;
    if(type=="deck-loop")return validLoopState(e)&&(e["placement"].isVoid()||placementValid(e["placement"]));
    if(!placementValid(e))return false;for(const auto* f:{"playing","launch","seamless","ramp"})if(!e[f].isBool())return false;
    if(!e["slide"].isVoid()){
        if(!integer(e["slide"],0,2))return false;
        if(static_cast<int>(e["slide"])>0&&(!static_cast<bool>(e["playing"])||!static_cast<bool>(e["seamless"])||static_cast<bool>(e["launch"])||static_cast<bool>(e["ramp"])))return false;
    }
    return true;
}
bool validTransportPlan(const juce::var& value){
    const auto* rows=value.getArray();if(!rows||rows->isEmpty()||rows->size()>2)return false;
    const auto& first=rows->getReference(0);
    for(int i=0;i<rows->size();++i){const auto& fact=rows->getReference(i);if(!validDeckFact(fact)||fact["t"].toString()!="deck-transport")return false;
        for(const auto* key:{"deck","peer","loadPeer","loadSeq"})if(fact[key]!=first[key])return false;
        if(rows->size()==1){if(static_cast<int>(fact["slide"])!=0)return false;}
        else if(static_cast<int>(fact["slide"])!=i+1)return false;
        if(i>0&&(static_cast<juce::int64>(fact["seq"])!=static_cast<juce::int64>(first["seq"])+1||static_cast<double>(fact["at"])<=static_cast<double>(first["at"])))return false;
    }
    if(rows->size()==2){const auto& last=rows->getReference(1);const double duration=(static_cast<double>(last["at"])-static_cast<double>(first["at"]))/1000,initial=first["rate"],final=last["rate"];
        if(duration<.25-1e-9||initial<=0||final<=0||std::abs(initial-final)>.16*final+1e-9||std::abs(static_cast<double>(last["pos"])-static_cast<double>(first["pos"])-initial*duration)>1e-6)return false;
    }return true;
}
DeckTimeline::Result DeckTimeline::ingestTransportPlan(const juce::var& plan){
    if(!validTransportPlan(plan))return Result::invalid;
    auto candidate=*this;bool changed=false,retained=false;
    for(const auto& fact:*plan.getArray()){const auto result=candidate.ingest(fact);if(result==Result::invalid)return Result::invalid;changed|=result==Result::changed;retained|=result==Result::retained;}
    if(!changed&&!retained)return Result::duplicate;*this=std::move(candidate);return changed?Result::changed:Result::retained;
}
bool sameLoad(const juce::var& l,const juce::var& a){
    if(!l.isObject()||l["identity"].toString().isEmpty()||static_cast<int>(l["deck"])!=static_cast<int>(a["deck"])||l["peer"].toString()!=a["loadPeer"].toString()||static_cast<juce::int64>(l["seq"])!=static_cast<juce::int64>(a["loadSeq"]))return false;
    const double duration=l["duration"];
    if(a["t"].toString()=="deck-retire")return true;
    if(a["t"].toString()=="deck-loop")return static_cast<double>(a["end"])<=duration&&(a["pending"].isVoid()||static_cast<double>(a["pending"])<=duration)&&(a["placement"].isVoid()||static_cast<double>(a["placement"]["pos"])<=duration);
    return static_cast<double>(a["pos"])<=duration;
}
DeckTimeline::Result DeckTimeline::ingest(const juce::var& e){
    if(!validDeckFact(e))return Result::invalid;const int index=e["deck"];auto& d=decks[static_cast<size_t>(index)];const auto stamp=eventStamp(e);
    const auto beforeLoad=load(index),beforeTransport=transport(index),beforeLoop=loop(index);
    if(e["t"].toString()=="deck-load"){
        const auto old=d.loads.find(stamp.peer);if(old!=d.loads.end()&&stamp.seq<=eventStamp(old->second).seq)return Result::duplicate;
        if(old==d.loads.end()&&d.loads.size()>=128)return Result::invalid;d.loads[stamp.peer]=retainFields(e);
        // Same-author load generations permanently retire old per-track history.
        for(auto it=d.banks.begin();it!=d.banks.end();)if(it->second.peer==stamp.peer&&it->second.seq<stamp.seq){for(const auto* authors:{&it->second.transports,&it->second.loops})for(const auto& [peer,h]:*authors)records-=h.rows.size();records-=it->second.retirements.size();it=d.banks.erase(it);}else ++it;
    }else {
        const auto known=d.loads.find(e["loadPeer"].toString());if(known!=d.loads.end()){
            const auto generation=static_cast<juce::int64>(e["loadSeq"]);
            if(eventStamp(known->second).seq>generation)return Result::duplicate;
            if(eventStamp(known->second).seq==generation&&!sameLoad(known->second,e))return Result::invalid;
        }
        const auto key=bankKey(e);auto existing=d.banks.find(key);if(existing==d.banks.end()&&d.banks.size()>=8)return Result::invalid;
        Bank candidate=existing==d.banks.end()?Bank{}:existing->second;candidate.peer=e["loadPeer"].toString();candidate.seq=e["loadSeq"];
        size_t beforeCount=candidate.retirements.size();for(const auto* authors:{&candidate.transports,&candidate.loops})for(const auto& [peer,h]:*authors)beforeCount+=h.rows.size();
        const auto type=e["t"].toString();const bool geometry=type=="deck-loop",retirement=type=="deck-retire";
        // A replay cannot smuggle different retirement data into an existing
        // action. Snapshot tombstones are independent, monotonic watermarks.
        if(!retirement){const auto& authors=geometry?candidate.loops:candidate.transports;const auto found=authors.find(stamp.peer);if(found!=authors.end()){
            const auto& h=found->second;if(stamp.seq<=h.retiredThrough||h.rows.contains(stamp.seq))return Result::duplicate;
            for(const auto& [seq,row]:h.rows)if(seq>stamp.seq&&static_cast<double>(row["at"])<=stamp.at)return Result::duplicate;
        }}
        const auto retire=[&](const juce::var& fact){
            const auto target=fact["cancelPeer"].toString();const auto through=static_cast<juce::int64>(fact["through"]);const auto found=candidate.retirements.find(target);
            if(found!=candidate.retirements.end()){const auto old=static_cast<juce::int64>(found->second["through"]);if(sameStamp(found->second,fact)&&old!=through)return Result::invalid;if(old>through||(old==through&&!newer(eventStamp(found->second),eventStamp(fact))))return Result::duplicate;}
            if(found==candidate.retirements.end()&&candidate.retirements.size()>=128)return Result::invalid;
            if(!candidate.transports.contains(target)&&candidate.transports.size()>=128)return Result::invalid;
            auto& history=candidate.transports[target];history.retiredThrough=std::max(history.retiredThrough,through);for(auto it=history.rows.begin();it!=history.rows.end();)if(it->first<=history.retiredThrough)it=history.rows.erase(it);else ++it;
            // Keep loop rows as sequence-order barriers. Resolve suppresses
            // retired placements while independent geometry keeps its history.
            candidate.retirements[target]=retainFields(fact);return Result::retained;
        };
        if(retirement){const auto result=retire(e);if(result==Result::invalid||result==Result::duplicate)return result;}
        else if(auto* targets=e["retireTargets"].getArray())for(const auto& target:*targets){
            const auto fact=object({{"t","deck-retire"},{"deck",e["deck"]},{"loadPeer",e["loadPeer"]},{"loadSeq",e["loadSeq"]},{"peer",e["peer"]},{"seq",e["seq"]},{"at",e["at"]},{"cancelPeer",target["peer"]},{"through",target["through"]}});
            if(retire(fact)==Result::invalid)return Result::invalid;
        }
        const auto insert=[&](auto& authors,const juce::var& fact){
            auto found=authors.find(stamp.peer);if(found==authors.end()&&authors.size()>=128)return Result::invalid;auto& h=authors[stamp.peer];
            if(stamp.seq<=h.retiredThrough||h.rows.contains(stamp.seq))return Result::duplicate;
            for(const auto& [seq,row]:h.rows)if(seq>stamp.seq&&static_cast<double>(row["at"])<=stamp.at)return Result::duplicate;
            const juce::int64 floor=fact["retiredThrough"].isVoid()?0:static_cast<juce::int64>(fact["retiredThrough"]);h.retiredThrough=std::max(h.retiredThrough,floor);
            for(auto it=h.rows.begin();it!=h.rows.end();)if(it->first<=h.retiredThrough||(it->first<stamp.seq&&static_cast<double>(it->second["at"])>=stamp.at))it=h.rows.erase(it);else ++it;
            if(h.rows.size()>=64)return Result::invalid;h.rows.emplace(stamp.seq,retainFields(fact));return Result::retained;
        };
        if(!retirement){const auto result=geometry?insert(candidate.loops,e):insert(candidate.transports,e);if(result==Result::invalid||result==Result::duplicate)return result;}
        if(geometry&&e["placement"].isObject()){
            const auto& p=e["placement"];const auto derived=object({{"t","deck-transport"},{"peer",e["peer"]},{"seq",e["seq"]},{"at",e["at"]},{"deck",e["deck"]},{"loadPeer",e["loadPeer"]},{"loadSeq",e["loadSeq"]},{"pos",p["pos"]},{"rate",p["rate"]},{"playing",p["playing"]},{"launch",p["launch"].isVoid()?juce::var(false):p["launch"]},{"seamless",p["seamless"].isVoid()?juce::var(true):p["seamless"]},{"ramp",p["ramp"].isVoid()?juce::var(false):p["ramp"]}});
            if(insert(candidate.transports,derived)==Result::invalid)return Result::invalid;
        }
        size_t afterCount=candidate.retirements.size();for(const auto* authors:{&candidate.transports,&candidate.loops})for(const auto& [peer,h]:*authors)afterCount+=h.rows.size();
        if(records-beforeCount+afterCount>1024)return Result::invalid;records=records-beforeCount+afterCount;d.banks[key]=std::move(candidate);
    }
    ++d.version;
    // A losing newest intent may still supply the current scheduled segment.
    return !sameStamp(beforeLoad,load(index))||!sameStamp(beforeTransport,transport(index))||!sameStamp(beforeLoop,loop(index))?Result::changed:Result::retained;
}
juce::var DeckTimeline::load(int index)const{if(index<0||index>=4)return {};juce::var result;for(const auto& [peer,e]:decks[static_cast<size_t>(index)].loads)if(laterAuthor(e,result))result=e;return result;}
juce::var DeckTimeline::resolve(int index,bool geometry,double at)const{
    if(index<0||index>=4||std::isnan(at))return {};const auto l=load(index);if(l.isVoid()||l["identity"].toString().isEmpty())return {};
    const auto& banks=decks[static_cast<size_t>(index)].banks;const auto found=banks.find(l["peer"].toString()+":"+juce::String(static_cast<juce::int64>(l["seq"])));if(found==banks.end())return {};
    juce::var result;const auto& authors=geometry?found->second.loops:found->second.transports;
    for(const auto& [peer,h]:authors){juce::var candidate;const auto retired=found->second.retirements.find(peer);for(auto it=h.rows.rbegin();it!=h.rows.rend();++it)if(static_cast<double>(it->second["at"])<=at&&sameLoad(l,it->second)){
        if(geometry&&it->second["placement"].isObject()&&retired!=found->second.retirements.end()&&it->first<=static_cast<juce::int64>(retired->second["through"]))continue;
        candidate=it->second;break;}if(candidate.isObject()&&laterAuthor(candidate,result))result=candidate;}return result;
}
juce::var DeckTimeline::transport(int index)const{return resolve(index,false,std::numeric_limits<double>::infinity());}
juce::var DeckTimeline::loop(int index)const{return resolve(index,true,std::numeric_limits<double>::infinity());}
juce::Array<juce::var> DeckTimeline::plan(int index,bool geometry,double now)const{
    juce::Array<juce::var> result;if(index<0||index>=4||!std::isfinite(now))return result;const auto l=load(index);const auto& banks=decks[static_cast<size_t>(index)].banks;
    const auto found=banks.find(l["peer"].toString()+":"+juce::String(static_cast<juce::int64>(l["seq"])));if(found==banks.end())return result;
    std::set<double> times;const auto& authors=geometry?found->second.loops:found->second.transports;for(const auto& [peer,h]:authors)for(const auto& [seq,e]:h.rows)if(static_cast<double>(e["at"])>now)times.insert(e["at"]);
    auto last=resolve(index,geometry,now);if(last.isObject())result.add(last);for(double at:times){const auto next=resolve(index,geometry,at);if(next.isObject()&&!sameStamp(next,last)){result.add(next);last=next;}}return result;
}
void DeckTimeline::advance(double now){
    if(!std::isfinite(now)||now<evaluationTime)return;evaluationTime=now;
    for(auto& d:decks)for(auto& [key,bank]:d.banks)for(auto* authors:{&bank.transports,&bank.loops})for(auto& [peer,h]:*authors){size_t past=0;for(const auto& [seq,e]:h.rows)past+=static_cast<double>(e["at"])<=now;
        for(auto it=h.rows.begin();it!=h.rows.end()&&past>8;)if(static_cast<double>(it->second["at"])<=now){h.retiredThrough=std::max(h.retiredThrough,it->first);it=h.rows.erase(it);--past;--records;}else ++it;
    }
}
juce::Array<juce::var> DeckTimeline::snapshot()const{
    juce::Array<juce::var> result;for(const auto& d:decks){for(const auto& [peer,fact]:d.loads)result.add(fact.clone());for(const auto& [key,bank]:d.banks){for(const auto* authors:{&bank.transports,&bank.loops})for(const auto& [peer,h]:*authors)for(const auto& [seq,fact]:h.rows){auto row=fact.clone();if(h.retiredThrough>0)row.getDynamicObject()->setProperty("retiredThrough",h.retiredThrough);result.add(row);}for(const auto& [target,fact]:bank.retirements)result.add(fact.clone());}}return result;
}
juce::Array<juce::var> DeckTimeline::pendingRetirements(int index,double now)const{
    juce::Array<juce::var> result;if(index<0||index>=4||!std::isfinite(now))return result;const auto l=load(index);if(l.isVoid())return result;
    const auto& banks=decks[static_cast<size_t>(index)].banks;const auto found=banks.find(l["peer"].toString()+":"+juce::String(static_cast<juce::int64>(l["seq"])));if(found==banks.end())return result;
    std::map<juce::String,juce::int64> through;for(const auto& [peer,h]:found->second.transports)for(const auto& [seq,fact]:h.rows)if(static_cast<double>(fact["at"])>now)through[peer]=std::max(through[peer],seq);
    for(const auto& [peer,seq]:through)result.add(object({{"peer",peer},{"through",seq}}));return result;
}
void DeckTimeline::clear(){for(auto& d:decks){d.loads.clear();d.banks.clear();++d.version;}records=0;evaluationTime=-std::numeric_limits<double>::infinity();}
juce::var nativeTransport(const juce::var& event,const juce::String& self,double localAtMs,double localNowMs,juce::int64 engineNowNs){
    if(!validDeckFact(event)||event["t"].toString()!="deck-transport"||!std::isfinite(localAtMs)||!std::isfinite(localNowMs))return {};
    const long double mapped=static_cast<long double>(engineNowNs)+(static_cast<long double>(localAtMs)-localNowMs)*1000000.L;
    if(mapped<std::numeric_limits<juce::int64>::min()||mapped>std::numeric_limits<juce::int64>::max())return {};
    return object({{"t","transport"},{"deck",event["deck"]},{"pos",event["pos"]},{"rate",event["rate"]},{"playing",event["playing"]},{"at_ns",static_cast<juce::int64>(std::round(mapped))},{"immediate",static_cast<bool>(event["launch"])&&event["peer"].toString()==self},{"seamless",event["seamless"]},{"ramp",event["ramp"]},{"releaseJog",true}});
}
}
