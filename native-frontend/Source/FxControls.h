#pragma once
#include "EngineFileHost.h"
#include <array>
#include <algorithm>
namespace syzygy {
inline constexpr std::array<const char*,12> fxControlPaths{"fx.select","fx.beats","fx.depth","fx.time","fx.on","fx.freqHi","fx.freqMid","fx.freqLow","fx.bpm","fx.automatic","fx.source","fx.assign"};
inline constexpr std::array<const char*,2> colorControlPaths{"scfx.type","scfx.param"};
inline constexpr std::array<const char*,6> colorControlNames{"space","dubecho","crush","sweep","noise","filter"};
inline bool colorControlPath(const juce::String& path){return path=="scfx.type"||path=="scfx.param";}
inline bool validColorValue(const juce::String& path,double value){return std::isfinite(value)&&(path=="scfx.type"?value>=-1&&value<=5&&std::floor(value)==value:path=="scfx.param"&&value>=0&&value<=1);}
inline constexpr std::array<double,12> fxBeatValues{.0625,.125,.25,.5,.75,1,1.5,2,3,4,8,16};
inline bool fxControlPath(const juce::String& path){return std::any_of(fxControlPaths.begin(),fxControlPaths.end(),[&](const auto* p){return path==p;});}
inline bool validFxValue(const juce::String& path,double value){
    if(!std::isfinite(value))return false;
    if(path=="fx.select")return value>=0&&value<=16&&std::floor(value)==value;
    if(path=="fx.beats")return std::find(fxBeatValues.begin(),fxBeatValues.end(),value)!=fxBeatValues.end();
    if(path=="fx.depth"||path=="fx.time")return value>=0&&value<=1;
    if(path=="fx.on"||path=="fx.automatic"||path=="fx.freqHi"||path=="fx.freqMid"||path=="fx.freqLow")return value==0||value==1;
    if(path=="fx.bpm")return value>=20&&value<=400;
    if(path=="fx.source")return value>=0&&value<=3&&std::floor(value)==value;
    if(path=="fx.assign")return value>=0&&value<=16&&std::floor(value)==value;
    return false;
}
}
