#include "SharedAnalysis.h"
#include <set>
namespace syzygy {
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
bool numeric(const juce::var& v,double low,double high){if(!v.isInt()&&!v.isInt64()&&!v.isDouble())return false;const double n=v;return std::isfinite(n)&&n>=low&&n<=high;}
bool integer(const juce::var& v,double low,double high){return numeric(v,low,high)&&std::floor(static_cast<double>(v))==static_cast<double>(v);}
std::vector<unsigned char> waveBytes(const juce::var& value,size_t stride){
    require(value.isString()&&value.toString().length()<=12*1024*1024,"Shared waveform exceeds limit");
    juce::MemoryBlock bytes;juce::MemoryOutputStream stream(bytes,false);
    require(juce::Base64::convertFromBase64(stream,value.toString()),"Invalid shared waveform encoding");stream.flush();
    require(bytes.getSize()<=8*1024*1024&&bytes.getSize()%stride==0,"Invalid shared waveform geometry");
    if(!bytes.getSize())return {};const auto* begin=static_cast<const unsigned char*>(bytes.getData());return {begin,begin+bytes.getSize()};
}
}
juce::var SharedAnalysis::record()const{
    juce::Array<juce::var> times;for(const auto time:beats)times.add(time);
    return object({{"schema","syzygy.analysis"},{"version",1},{"identity",identity},{"frames",frames},{"sampleRate",sampleRate},{"channels",channels},{"prepared",prepared},{"title",title},{"artist",artist},{"key",key},{"bpm",bpm},{"firstBeatSec",origin},{"variable",variable},{"beats",times},{"hotCues",hotCues.isArray()?hotCues.clone():juce::var(juce::Array<juce::var>{})},{"threeBand",juce::Base64::toBase64(bands.data(),bands.size())},{"rgb",juce::Base64::toBase64(rgb.data(),rgb.size())}});
}
SharedAnalysis SharedAnalysis::parse(const juce::var& v,const juce::String& expectedIdentity){
    require(v.isObject()&&v["schema"].toString()=="syzygy.analysis"&&integer(v["version"],1,1),"Unsupported shared analysis version");
    SharedAnalysis a;require(v["identity"].isString(),"Missing shared audio identity");a.identity=v["identity"].toString();
    require(a.identity==expectedIdentity&&a.identity.length()==64&&a.identity.containsOnly("0123456789abcdef"),"Shared analysis belongs to different audio");
    require(integer(v["frames"],1,100000000)&&numeric(v["sampleRate"],8000,384000)&&integer(v["channels"],1,2),"Invalid shared audio dimensions");
    a.frames=static_cast<juce::int64>(v["frames"]);a.sampleRate=v["sampleRate"];a.channels=v["channels"];
    require(v["prepared"].isBool()&&v["variable"].isBool(),"Invalid shared analysis flags");a.prepared=v["prepared"];a.variable=v["variable"];
    for(const auto* field:{"title","artist","key"})require(v[field].isString()&&v[field].toString().length()<=(juce::String(field)=="key"?32:512),"Invalid shared track text");a.title=v["title"].toString();a.artist=v["artist"].toString();a.key=v["key"].toString();
    require(numeric(v["bpm"],0,400)&&(static_cast<double>(v["bpm"])==0||static_cast<double>(v["bpm"])>=20)&&numeric(v["firstBeatSec"],-86400,86400),"Invalid shared beatgrid");a.bpm=v["bpm"];a.origin=v["firstBeatSec"];
    const auto* beats=v["beats"].getArray();require(beats&&beats->size()<=500000,"Invalid shared beat array");
    for(const auto& beat:*beats){require(numeric(beat,-86400,86400)&&(a.beats.empty()||static_cast<double>(beat)>a.beats.back()),"Shared beats must increase strictly");a.beats.push_back(beat);}
    require(a.variable?(a.bpm>0&&a.beats.size()>=2):a.beats.empty(),"Shared beatgrid mode does not match its beats");
    const auto* cues=v["hotCues"].getArray();require(cues&&cues->size()<=8,"Invalid shared hot-cue bank");std::set<int> slots;juce::Array<juce::var> normalized;
    for(const auto& cue:*cues){
        require(cue.isObject()&&integer(cue["hotCue"],1,8)&&numeric(cue["timeSec"],0,a.duration()),"Invalid shared cue position");const int slot=cue["hotCue"];require(slots.insert(slot).second,"Duplicate shared cue slot");
        require(cue["comment"].isString()&&cue["comment"].toString().length()<=512,"Invalid shared cue label");const auto color=cue["color"];for(const auto* c:{"r","g","b"})require(integer(color[c],0,255),"Invalid shared cue color");
        auto row=object({{"hotCue",slot},{"timeSec",cue["timeSec"]},{"comment",cue["comment"]},{"color",object({{"r",color["r"]},{"g",color["g"]},{"b",color["b"]}})}});
        if(!cue["loopTimeSec"].isVoid()){require(numeric(cue["loopTimeSec"],0,a.duration())&&static_cast<double>(cue["loopTimeSec"])>static_cast<double>(cue["timeSec"]),"Invalid shared cue loop");row.getDynamicObject()->setProperty("loopTimeSec",cue["loopTimeSec"]);}normalized.add(row);
    }a.hotCues=normalized;a.bands=waveBytes(v["threeBand"],3);a.rgb=waveBytes(v["rgb"],2);return a;
}
void SharedAnalysis::validateAudio(juce::int64 actualFrames,double actualRate,int actualChannels)const{require(frames==actualFrames&&std::isfinite(actualRate)&&std::abs(sampleRate-actualRate)<1e-6&&channels==actualChannels,"Decoded audio does not match shared analysis");}
}
