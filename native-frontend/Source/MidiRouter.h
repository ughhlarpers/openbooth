#pragma once
#include "EngineFileHost.h"
#include "BeatLoopSizes.h"
#include "BeatJumpSizes.h"
#include <map>
#include <set>
#include <optional>
#include <array>
namespace syzygy {
struct MidiTarget {juce::String id,label;bool button=false,encoder=false,jog=false;};
inline std::vector<MidiTarget> midiTargets(){std::vector<MidiTarget> out;
    for(int d=0;d<4;++d){const auto prefix="d"+juce::String(d)+"@cdj-3000x:";const auto label="Deck "+juce::String::charToString(static_cast<juce::juce_wchar>('A'+d))+" / ";
        out.push_back({"midi:cdj-deck-"+juce::String(d),"CDJ player / Assign to deck "+juce::String::charToString(static_cast<juce::juce_wchar>('A'+d)),true});
        for(auto* key:{"play","cue","sync","master","temporeset","temporange","mastertempo","quantize","reloop","loopin","loopout","nudgeback","nudgefwd","jog/touch","jogmode/toggle","beatloop4","beatloop8","beatjumpl","beatjumpr","screen/view=grid","screen/grid=back","screen/grid=forward","screen/grid=reset"})out.push_back({prefix+key,label+key,true});
        for(const auto& size:beatLoopSizes)out.push_back({prefix+size.midiAction,label+"Loop length "+size.label,true});
        for(const auto& size:beatJumpSizes){
            out.push_back({prefix+"screen/jump="+size.argument,label+"Jump forward "+size.label,true});
            out.push_back({prefix+"screen/jump=-"+size.argument,label+"Jump back "+size.label,true});
        }
        out.push_back({prefix+"tempo",label+"Pitch"});out.push_back({prefix+"jog",label+"Jog side / bend",false,false,true});out.push_back({prefix+"jogtop",label+"Jog top / scratch",false,false,true});
        for(int h=0;h<8;++h)out.push_back({prefix+"hotcue"+juce::String(h),label+"Hot cue "+juce::String(h+1),true});
        for(auto* key:{"trim","eqHi","eqMid","eqLo","color","fader","cue"})out.push_back({"mx@djm-a9:ch"+juce::String(d)+"."+key,label+key,juce::String(key)=="cue"});
        out.push_back({"midi:d"+juce::String(d)+".cue-set",label+"Set main cue at playhead",true});
        out.push_back({"midi:d"+juce::String(d)+".browse",label+"Browse library for this deck",true});
        out.push_back({"midi:d"+juce::String(d)+".jump-size",label+"Beat jump length",false,true});
        for(auto* key:{"auto-loop","loop-half","loop-double","loop-size","quantize-division"})out.push_back({"midi:d"+juce::String(d)+"."+key,label+key,juce::String(key)!="loop-size"&&juce::String(key)!="quantize-division",juce::String(key)=="loop-size"||juce::String(key)=="quantize-division"});}
    for(auto* key:{"left","right","pair"})out.push_back({"midi:deck-"+juce::String(key),"Deck bank / "+juce::String(key),true});
    out.push_back({"midi:library.step","Library / Select track",false,true});
    out.push_back({"midi:library.load","Library / Load selected track",true});
    out.push_back({"control:master.gain","Master level"});
    out.push_back({"mx@djm-a9:hpa.mix","Headphones / Cue mix"});
    out.push_back({"mx@djm-a9:hpa.level","Headphones / Level"});
    out.push_back({"mx@djm-a9:fx.depth","Beat FX / Depth"});
    out.push_back({"mx@djm-a9:fx.time","Beat FX / Time"});
    out.push_back({"mx@djm-a9:fx.select","Beat FX / Select effect"});
#if defined(SYZYGY_SOURCE_ONLY)
    out.push_back({"mx@djm-a9:xf.pos","Crossfader"});
    out.push_back({"mx@djm-a9:xf.curve","Crossfader curve"});
    for(int d=0;d<4;++d)out.push_back({"mx@djm-a9:ch"+juce::String(d)+".xfassign","Channel "+juce::String(d+1)+" crossfader route"});
#endif
    for(const auto& [key,label]:std::initializer_list<std::pair<const char*,const char*>>{
        {"onoff","On or off"},{"beatl","Shorter beat"},{"beatr","Longer beat"},{"tap","Tap tempo"},
        {"autotap","Auto tempo"},{"freqHi","High band"},{"freqMid","Mid band"},{"freqLow","Low band"},
        {"ch0","Channel A"},{"ch1","Channel B"},{"ch2","Channel C"},{"ch3","Channel D"},{"mst","Master"}})
        out.push_back({"mx@djm-a9:fx."+juce::String(key),"Beat FX / "+juce::String(label),true});
    out.push_back({"mx@djm-a9:scfx.param","Color FX / Parameter"});
    for(const auto& [key,label]:std::initializer_list<std::pair<const char*,const char*>>{
        {"space","Space"},{"dubecho","Dub Echo"},{"crush","Crush"},{"sweep","Sweep"},{"noise","Noise"},{"filter","Filter"}})
        out.push_back({"mx@djm-a9:scfx."+juce::String(key),"Color FX / "+juce::String(label),true});
    for(int i=0;i<17;++i)out.push_back({"mx@djm-a9:fx.effect."+juce::String(i),"Beat FX / Select effect "+juce::String(i+1),true});
    for(int i=0;i<5;++i)out.push_back({"mx@djm-a9:fx.route."+juce::String(i),i==4?"Beat FX / Route to master":"Beat FX / Route to channel "+juce::String(i+1),true});
    return out;}
struct MidiPacket {
    int type=0,channel=0,number=0,value=0; // note=0, CC=1, pitch=2; zero-based channel
    bool operator==(const MidiPacket& x)const{return type==x.type&&channel==x.channel&&number==x.number;}
    static std::optional<MidiPacket> parse(const unsigned char* bytes,int size){if(size!=3||bytes[1]>127||bytes[2]>127)return {};const int kind=bytes[0]&0xf0;
        if(kind!=0x80&&kind!=0x90&&kind!=0xb0&&kind!=0xe0)return {};
        return MidiPacket{kind==0xb0?1:kind==0xe0?2:0,bytes[0]&15,kind==0xe0?0:bytes[1],kind==0x80?0:kind==0xe0?(bytes[2]<<7)|bytes[1]:bytes[2]};}
    juce::String key()const{return juce::String(type)+":"+juce::String(channel)+":"+juce::String(number);}
};
struct MidiBinding {juce::String target,mode="button",inputId;MidiPacket source;std::optional<MidiPacket> modifier;int threshold=1,lsb=-1;double sensitivity=1;bool invert=false,fixedDeck=false;};
class MidiRouter {
    struct Held {juce::String target;std::optional<MidiPacket> modifier;};
    std::map<size_t,Held> held;
    // Physical presses survive cancellation of their routed action.
    struct ButtonPress {std::optional<size_t> binding;int threshold;bool invert;};
    using InputKey=std::pair<juce::String,juce::String>;
    std::map<InputKey,ButtonPress> physicalPresses;
    std::map<InputKey,int> values;
    struct ControlPair {
        int coarse=-1,fine=-1;
        bool awaitingFineForPickup=false;
        bool complete() const {return coarse>=0&&fine>=0;}
        int value() const {return (coarse<<7)|fine;}
    };
    std::map<size_t,ControlPair> pairs;
    std::map<size_t,bool> pressed;
    std::map<size_t,int> positions; // jog positions and pickup, where -1 means no sample yet
    // Keep ownership through a deck reassignment so only affected gestures end.
    std::set<std::pair<size_t,juce::String>> activeJogTargets;

    juce::String routeWithBank(const juce::String& value,const std::array<int,2>& bank)const{
        if(!layered)return value;
        for(int side=0;side<2;++side){
            const auto from=juce::String(side),to=juce::String(bank[static_cast<size_t>(side)]);
            if(value.startsWith("d"+from+"@"))return "d"+to+value.substring(2);
            if(value.startsWith("midi:d"+from+"."))return "midi:d"+to+value.substring(7);
            if(value.startsWith("mx@djm-a9:ch"+from+"."))return "mx@djm-a9:ch"+to+value.substring(13);
        }
        return value;
    }

    static int assignedCdjDeck(const MidiBinding& binding){
        if(!binding.fixedDeck||binding.inputId.isEmpty()
            ||!binding.target.startsWithChar('d')||!binding.target.substring(2).startsWith("@cdj-3000x:"))
            return -1;
        const int deck=static_cast<int>(binding.target[1])-'0';
        return juce::isPositiveAndBelow(deck,4)?deck:-1;
    }

    static bool belongsToInput(const MidiBinding& binding,const juce::String& inputId,bool legacyInput){
        return binding.inputId.isEmpty()?legacyInput:binding.inputId==inputId;
    }

    static double normalizedAxisValue(const MidiBinding& binding,int raw,int maximum){
        auto normalized=static_cast<double>(raw)/maximum;
        if(binding.mode=="center-7bit")
            normalized=raw<63?.5*raw/63.:raw>65?.5+.5*(raw-65)/62.:.5;
        return binding.invert?1.-normalized:normalized;
    }

    bool armPickup(size_t index){
        const auto& b=bindings[index];
        const bool pitch=b.target.endsWith("@cdj-3000x:tempo");
        const bool channelKnob=b.target.startsWith("mx@djm-a9:ch")&&!b.target.endsWith(".xfassign");
        const bool programmeLevel=b.target=="control:master.gain"||b.target=="mx@djm-a9:xf.pos";
        if(!(pitch||channelKnob||programmeLevel)||
           (b.mode!="absolute"&&b.mode!="cc14"&&b.mode!="center-7bit"))
            return false;
        positions[index]=-1;
        return true;
    }

    bool consumePickup(size_t index,const MidiBinding& binding,const juce::String& target,int raw,int maximum){
        const auto pending=positions.find(index);
        if(pending==positions.end())return false;
        if(!pickupPosition){
            positions.erase(pending);
            return false;
        }
        const auto destination=pickupPosition(target);
        const auto distance=normalizedAxisValue(binding,raw,maximum)-destination;
        const int previous=pending->second;
        const bool crossed=previous>=0&&(normalizedAxisValue(binding,previous,maximum)-destination)*distance<=0.;
        if(!crossed&&std::abs(distance)>.5/maximum){
            pending->second=raw;
            if(previous<0)output(target,"pickup");
        }else{
            positions.erase(pending);
            output(target,"pickup-complete");
        }
        return true;
    }

    template<class Predicate>
    void releaseBindings(Predicate belongs,bool keepPendingPickup=false){
        std::erase_if(pairs,[&](const auto& entry){return belongs(entry.first);});
        std::erase_if(pressed,[&](const auto& entry){return belongs(entry.first);});
        for(auto it=positions.begin();it!=positions.end();){
            if(!belongs(it->first)){++it;continue;}
            if(keepPendingPickup&&bindings[it->first].mode!="jog-position14"){
                // A missing input does not cancel pickup or supply a crossing sample.
                it->second=-1;
                ++it;
            }else it=positions.erase(it);
        }
        for(auto it=activeJogTargets.begin();it!=activeJogTargets.end();){
            if(!belongs(it->first)){++it;continue;}
            const auto targetId=it->second;
            it=activeJogTargets.erase(it);
            output(targetId,"up");
        }
        for(auto it=held.begin();it!=held.end();){
            if(!belongs(it->first)){++it;continue;}
            const auto targetId=it->second.target;
            it=held.erase(it);
            output(targetId,"up");
        }
    }

    template<class Map>
    static void shiftRowsAfterRemoval(Map& rows,size_t removed){
        for(auto it=rows.upper_bound(removed);it!=rows.end();){
            auto row=rows.extract(it++);
            --row.key();
            rows.insert(std::move(row));
        }
    }

    void assignCdjDeck(const juce::String& inputId,int channel,int destination){
        const auto initiatingPlayer=[&](const MidiBinding& b){return b.inputId==inputId&&b.source.channel==channel;};
        const auto current=std::find_if(bindings.begin(),bindings.end(),[&](const auto& b){
            return initiatingPlayer(b)&&assignedCdjDeck(b)>=0;
        });
        if(current==bindings.end())return;
        const int oldDeck=assignedCdjDeck(*current);
        if(oldDeck==destination)return;
        const auto affected=[&](const MidiBinding& b){
            return assignedCdjDeck(b)>=0&&(initiatingPlayer(b)||assignedCdjDeck(b)==destination);
        };
        auto draft=profileDraft();
        for(auto& binding:draft.bindings){
            if(!affected(binding))continue;
            const int next=initiatingPlayer(binding)?destination:oldDeck;
            binding.target="d"+juce::String(next)+binding.target.substring(2);
        }
        if(persistDeckAssignment&&!persistDeckAssignment(draft.save()))return;

        // Release gestures on their old decks only after the new routes are saved.
        // Keep physical button ownership so pending releases cannot operate a new deck.
        releaseBindings([&](size_t i){return affected(bindings[i]);});
        bindings.swap(draft.bindings);
        for(size_t i=0;i<bindings.size();++i)if(affected(draft.bindings[i]))armPickup(i);
        if(onCdjDeckAssigned)onCdjDeckAssigned(destination);
    }
public:
    struct Event {juce::String target,kind;double value=0;};
    std::vector<MidiBinding> bindings;
    std::set<int> cdjDecksForInput(const juce::String& input)const{
        std::set<int> decks;
        for(const auto& binding:bindings){
            if(binding.inputId!=input)continue;
            const int deck=assignedCdjDeck(binding);
            if(deck>=0)decks.insert(deck);
        }
        return decks;
    }
    bool layered=false;
    std::array<int,2> layers{0,1};
    juce::String name="My controller";
    std::function<void(const Event&)> emit;
    std::function<bool(const juce::var&)> persistDeckAssignment;
    std::function<void(int)> onCdjDeckAssigned;
    std::function<double(const juce::String&)> pickupPosition;
    static const MidiTarget* target(const juce::String& id){static const auto all=midiTargets();for(const auto& t:all)if(t.id==id)return &t;return nullptr;}
    juce::String route(const juce::String& value)const{return routeWithBank(value,layers);}
    juce::String bindingTarget(const MidiBinding& binding)const{return binding.fixedDeck?binding.target:route(binding.target);}
    void output(const juce::String& targetId,const juce::String& kind,double value=0){if(emit)emit({targetId,kind,value});}
    void releaseAll(){auto jogs=std::move(activeJogTargets);activeJogTargets.clear();for(const auto& jog:jogs)output(jog.second,"up");auto old=std::move(held);held.clear();for(const auto& [id,h]:old)output(h.target,"up");values.clear();physicalPresses.clear();pairs.clear();pressed.clear();positions.clear();}
    void armInputPickup(const juce::String& inputId,bool legacyInput){
        for(size_t i=0;i<bindings.size();++i)
            if(belongsToInput(bindings[i],inputId,legacyInput))armPickup(i);
    }
    void armPickupFrom(size_t first){
        for(size_t i=first;i<bindings.size();++i)armPickup(i);
    }
    void releaseInput(const juce::String& inputId,bool legacyInput){
        const auto belongs=[&](size_t index){return belongsToInput(bindings[index],inputId,legacyInput);};
        std::erase_if(values,[&](const auto& entry){return entry.first.first==inputId;});
        std::erase_if(physicalPresses,[&](const auto& entry){return entry.first.first==inputId;});
        releaseBindings(belongs,true);
    }
    void switchBank(const juce::String& which){
        auto next=layers;
        if(which=="left")next[0]=layers[0]==0?2:0;
        else if(which=="right")next[1]=layers[1]==1?3:1;
        else next=layers==std::array<int,2>{0,1}?std::array<int,2>{2,3}:std::array<int,2>{0,1};
        // The held actions still own their original destinations. Preserve
        // physical press and modifier state until the controller releases them.
        const auto moved=[&](size_t i){
            const auto& binding=bindings[i];
            return !binding.fixedDeck&&route(binding.target)!=routeWithBank(binding.target,next);
        };
        releaseBindings(moved);
        for(size_t i=0;i<bindings.size();++i)if(moved(i))armPickup(i);
        layers=next;
    }
    static double relative(const juce::String& mode,int v){if(mode=="relative-offset")return v-64;if(mode=="relative-signed")return v<64?v:-(v-64);return v<64?v:v-128;}
    void accept(const MidiPacket& m,const juce::String& inputId={},bool legacyInput=true){
        const auto belongs=[&](const MidiBinding& binding){return belongsToInput(binding,inputId,legacyInput);};
        const InputKey key{inputId,m.key()};
        values[key]=m.value;
        for(auto it=held.begin();it!=held.end();)if(belongs(bindings[it->first])&&it->second.modifier&&*it->second.modifier==m&&m.value<it->second.modifier->value){output(it->second.target,"up");pressed[it->first]=false;it=held.erase(it);}else ++it;
        if(const auto press=physicalPresses.find(key);press!=physicalPresses.end()){
            const auto owner=press->second;if((m.value>=owner.threshold)!=owner.invert)return;
            physicalPresses.erase(press);
            if(!owner.binding)return;
            pressed[*owner.binding]=false;
            if(const auto active=held.find(*owner.binding);active!=held.end()){const auto targetId=active->second.target;held.erase(active);output(targetId,"up");}return;
        }
        std::optional<size_t> selected;
        for(size_t i=0;i<bindings.size();++i){const auto& b=bindings[i];const bool match=b.source==m||(b.lsb>=0&&m.type==1&&b.source.channel==m.channel&&m.number==b.lsb);if(!belongs(b)||!match)continue;
            if(held.contains(i)){selected=i;break;}
            if(b.modifier&&values[{inputId,b.modifier->key()}]<b.modifier->value)continue;
            const auto priority=[](const MidiBinding& binding){
                return (binding.inputId.isNotEmpty()?2:0)+(binding.modifier?1:0);
            };
            if(!selected||priority(b)>priority(bindings[*selected]))selected=i;
        }
        if(!selected)return;const auto i=*selected;const auto& b=bindings[i];auto routed=bindingTarget(b);
        if(b.mode=="state"){output(routed,"state",((m.value>=b.threshold)!=b.invert)?1.:0.);return;}
        if(b.mode=="button"||b.mode=="trigger"){const bool down=(m.value>=b.threshold)!=b.invert;const bool prior=pressed[i];pressed[i]=down;
            if(down&&!prior){physicalPresses[key]={i,b.threshold,b.invert};if(routed.startsWith("midi:deck-")){if(layered){switchBank(routed.substring(10));pressed[i]=true;held[i]={routed,b.modifier};}return;}
                if(routed.startsWith("midi:cdj-deck-")){
                    assignCdjDeck(inputId,m.channel,static_cast<int>(routed.getLastCharacter())-'0');
                    return;
                }
                output(routed,"down");if(b.mode=="trigger")output(routed,"up");else held[i]={routed,b.modifier};}
            else if(!down&&held.contains(i)){output(held[i].target,"up");held.erase(i);}return;}
        int value=m.value,max=m.type==2?16383:127;
        if(b.lsb>=0){
            auto& pair=pairs[i];
            const bool coarseMessage=m.number==b.source.number;
            const bool hadValue=pair.complete();
            max=16383;
            // During pickup, give a coarse update's fine message a chance to
            // arrive. A second coarse message completes a coarse-only move
            // using the last fine value before processing the new move.
            if(coarseMessage&&pair.awaitingFineForPickup)
                consumePickup(i,b,routed,pair.value(),max);
            if(coarseMessage)pair.coarse=m.value;
            else pair.fine=m.value;
            pair.awaitingFineForPickup=coarseMessage&&hadValue&&b.mode=="cc14"&&positions.contains(i)&&pickupPosition;
            if(!pair.complete()||pair.awaitingFineForPickup)return;
            value=pair.value();
        }
        if(b.mode.startsWith("jog-")){
            if(routed.endsWith(":jogtop")){const auto touch=routed.upToLastOccurrenceOf(":",true,false)+"jog/touch";bool hasTouch=false,touched=false;for(const auto& binding:bindings)hasTouch|=belongs(binding)&&bindingTarget(binding)==touch;for(const auto& [id,h]:held)touched|=belongs(bindings[id])&&h.target==touch;
                if(hasTouch&&!touched)routed=routed.dropLastCharacters(6)+"jog";}
            activeJogTargets.emplace(i,routed);const auto sign=b.invert?-1.:1.;
            if(b.mode=="jog-speed"){output(routed,"speed",(value-64.)/(value>=64?63.:64.)*4*sign*b.sensitivity);return;}
            if(b.mode=="jog-position14"){const auto old=positions.find(i);const bool first=old==positions.end();const auto previous=first?value:old->second;positions[i]=value;if(first)return;auto delta=(value-previous)&16383;if(delta>8192)delta-=16384;if(delta)output(routed,"rel",delta/128.*sign*b.sensitivity);return;}
            const auto delta=relative(b.mode=="jog-offset"?"relative-offset":b.mode=="jog-signed"?"relative-signed":"relative-2c",value)*sign*b.sensitivity;if(delta)output(routed,"rel",delta);return;
        }
        if(b.mode=="absolute"||b.mode=="cc14"||b.mode=="center-7bit"){
            if(!consumePickup(i,b,routed,value,max))
                output(routed,"abs",normalizedAxisValue(b,value,max));
        }
        else {const auto delta=relative(b.mode,value)*b.sensitivity*(b.invert?-1:1);if(delta)output(routed,"rel",delta);}
    }
    void validate(const MidiBinding& b)const{if(b.inputId.length()>1024)throw std::runtime_error("Invalid MIDI input identifier");const auto* t=target(b.target);if(!t)throw std::runtime_error(("Control is not implemented in the native build: "+b.target).toStdString());
        const bool button=b.mode=="button"||b.mode=="trigger"||b.mode=="state",rel=b.mode.startsWith("relative-"),jog=b.mode.startsWith("jog-");
        if(!button&&b.mode!="center-7bit"&&b.mode!="absolute"&&b.mode!="cc14"&&b.mode!="relative-2c"&&b.mode!="relative-offset"&&b.mode!="relative-signed"&&b.mode!="jog-speed"&&b.mode!="jog-2c"&&b.mode!="jog-offset"&&b.mode!="jog-signed"&&b.mode!="jog-position14")throw std::runtime_error("Unsupported MIDI mode");
        if((b.mode=="center-7bit"&&b.source.type!=1)||(b.mode=="state"&&!(b.target.startsWith("mx@djm-a9:")&&(b.target.endsWith(".cue")||b.target.startsWith("mx@djm-a9:scfx.")||b.target.startsWith("mx@djm-a9:fx.freq"))))||t->jog!=jog||(b.target.endsWith("jog/touch")&&b.mode!="button")||t->button!=button||(t->encoder&&!rel)||(!button&&b.source.type==0)||(button&&b.source.type==2)||((rel||b.mode=="cc14"||(jog&&b.mode!="jog-position14"))&&b.source.type!=1))throw std::runtime_error("MIDI mode does not suit this control/message");
        if(b.source.type<0||b.source.type>2||b.source.channel<0||b.source.channel>15||b.source.number<0||b.source.number>127||b.threshold<1||b.threshold>127||!std::isfinite(b.sensitivity)||b.sensitivity<.05||b.sensitivity>8)throw std::runtime_error("Invalid MIDI mapping range");
        if((b.mode=="cc14"||(b.mode=="jog-position14"&&b.source.type==1))&&(b.lsb<0||b.lsb>127||b.lsb==b.source.number))throw std::runtime_error("14-bit CC requires a distinct LSB controller");
        if(b.modifier){const auto& m=*b.modifier;if(m.type<0||m.type>1||m.channel<0||m.channel>15||m.number<0||m.number>127||m.value<1||m.value>127||m==b.source)throw std::runtime_error("Invalid modifier button");}}
    size_t bind(MidiBinding b){validate(b);std::optional<size_t> replace;
        for(size_t i=0;i<bindings.size();++i){const auto& old=bindings[i];const bool sameModifier=(!old.modifier&&!b.modifier)||(old.modifier&&b.modifier&&*old.modifier==*b.modifier);if(old.inputId!=b.inputId||!sameModifier||old.source.type!=b.source.type||old.source.channel!=b.source.channel)continue;
            if(old.source==b.source&&old.lsb==b.lsb){replace=i;continue;}
            for(int n:{b.source.number,b.lsb})if(n>=0&&(n==old.source.number||n==old.lsb))throw std::runtime_error("MIDI source overlaps an existing 14-bit mapping");}
        if(!replace&&bindings.size()>=512)throw std::runtime_error("512 mappings is the limit");
        if(replace){
            // Replacing an existing row preserves all unrelated binding indices
            // and their active control state.
            releaseBindings([&](size_t index){return index==*replace;});
            bindings[*replace]=std::move(b);
            return *replace;
        }
        bindings.push_back(std::move(b));
        return bindings.size()-1;
    }
    void bindLearned(MidiBinding binding){
        const auto index=bind(std::move(binding));
        if(!pickupPosition||!armPickup(index))return;
        const auto& learned=bindings[index];
        // Learn consumes the MSB of a 14-bit CC. Wait for a complete pair.
        if(learned.lsb>=0)return;
        const int raw=learned.source.value;
        const int maximum=learned.source.type==2?16383:127;
        const auto routed=bindingTarget(learned);
        const auto destination=pickupPosition(routed);
        if(std::abs(normalizedAxisValue(learned,raw,maximum)-destination)<=.5/maximum){
            positions.erase(index);
            return;
        }
        positions[index]=raw;
        output(routed,"pickup");
    }
    bool removeBinding(size_t index){
        if(index>=bindings.size())return false;
        releaseBindings([&](size_t row){return row==index;});
        // A deleted button still owns its physical press until it is released.
        for(auto& [key,press]:physicalPresses){
            if(press.binding==index)press.binding.reset();
            else if(press.binding&&*press.binding>index)--*press.binding;
        }
        shiftRowsAfterRemoval(held,index);
        shiftRowsAfterRemoval(pairs,index);
        shiftRowsAfterRemoval(pressed,index);
        shiftRowsAfterRemoval(positions,index);
        for(auto it=activeJogTargets.lower_bound({index,{}});it!=activeJogTargets.end();){
            auto row=activeJogTargets.extract(it++);
            --row.value().first;
            activeJogTargets.insert(std::move(row));
        }
        bindings.erase(bindings.begin()+static_cast<std::ptrdiff_t>(index));
        return true;
    }
    MidiRouter profileDraft() const {
        MidiRouter draft;
        draft.bindings=bindings;
        draft.name=name;
        draft.layered=layered;
        return draft;
    }
    juce::var save()const{juce::Array<juce::var> rows;const auto packet=[](const MidiPacket& m){return object({{"type",m.type==0?"note":m.type==1?"cc":"pb"},{"channel",m.channel},{"number",m.number},{"threshold",m.value}});};
        for(size_t i=0;i<bindings.size();++i){const auto& b=bindings[i];auto row=packet(b.source);auto* o=row.getDynamicObject();o->setProperty("id",juce::String(static_cast<int>(i)));o->setProperty("target",b.target);if(b.inputId.isNotEmpty())o->setProperty("inputId",b.inputId);o->setProperty("mode",b.mode);o->setProperty("threshold",b.threshold);o->setProperty("sensitivity",b.sensitivity);o->setProperty("invert",b.invert);if(b.fixedDeck)o->setProperty("fixedDeck",true);if(b.lsb>=0)o->setProperty("lsb",b.lsb);if(b.modifier)o->setProperty("modifier",packet(*b.modifier));rows.add(row);}
        return object({{"schemaVersion",1},{"profile",object({{"name",name},{"deckRouting",layered?"layered":"fixed"},{"device",object({{"name","Select MIDI input in Syzygy"}})},{"bindings",rows}})}});}
    void load(const juce::var& value){if(static_cast<int>(value["schemaVersion"])!=1||!value["profile"].isObject())throw std::runtime_error("Unsupported MIDI profile");const auto p=value["profile"];auto* rows=p["bindings"].getArray();if(!rows||rows->size()>512)throw std::runtime_error("Invalid mappings array");
        std::vector<MidiBinding> next;std::set<InputKey> keys;const auto parse=[](const juce::var& v){const auto type=v["type"].toString();if(type!="note"&&type!="cc"&&type!="pb")throw std::runtime_error("Invalid MIDI message type");return MidiPacket{type=="note"?0:type=="cc"?1:2,static_cast<int>(v["channel"]),static_cast<int>(v["number"]),v["threshold"].isVoid()?1:static_cast<int>(v["threshold"])};};
        for(const auto& row:*rows){MidiBinding b;b.source=parse(row);b.target=row["target"].toString();b.inputId=row["inputId"].toString();b.mode=row["mode"].toString();b.invert=row["invert"];b.fixedDeck=row["fixedDeck"];b.threshold=row["threshold"].isVoid()?1:static_cast<int>(row["threshold"]);b.sensitivity=row["sensitivity"].isVoid()?1:static_cast<double>(row["sensitivity"]);if(!row["lsb"].isVoid())b.lsb=row["lsb"];if(row["modifier"].isObject())b.modifier=parse(row["modifier"]);validate(b);
            for(int number:{b.source.number,b.lsb})if(number>=0){const auto key=juce::String(b.source.type)+":"+juce::String(b.source.channel)+":"+juce::String(number)+":"+(b.modifier?b.modifier->key():juce::String{});if(!keys.emplace(b.inputId,key).second)throw std::runtime_error("Duplicate MIDI source; import left unchanged");}next.push_back(b);}
        const auto nextName=p["name"].toString().trim();if(nextName.isEmpty()||nextName.length()>80)throw std::runtime_error("Invalid profile name");releaseAll();bindings=std::move(next);name=nextName;layered=p["deckRouting"].toString()=="layered";layers={0,1};}
};
}
