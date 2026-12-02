#pragma once
#include "EngineFileHost.h"
#include "QuantizationSetting.h"
namespace syzygy {
inline juce::File quantizationPreferencesFile(){
    const auto home=juce::SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME","");
    return (home.isEmpty()?juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory):juce::File(home)).getChildFile("SyzygyNativePreview/deck-controls.json");
}
inline std::array<int,4> readQuantizationPreferences(){
    std::array<int,4> result{10,10,10,10};const auto file=quantizationPreferencesFile();
    try{if(file.existsAsFile()&&file.getSize()<=4096){const auto data=readJson(file);const auto* values=data["quantization"].getArray();
        if(static_cast<int>(data["version"])==1&&values&&values->size()==4)for(int i=0;i<4;++i){const auto& value=values->getReference(i);if((value.isInt()||value.isDouble()||value.isInt64())&&QuantizationSetting::valid(value))result[static_cast<size_t>(i)]=static_cast<int>(value);}
    }}catch(...){}return result;
}
inline void writeQuantizationPreferences(const std::array<int,4>& values){
    const auto file=quantizationPreferencesFile();if(!file.getParentDirectory().createDirectory())throw std::runtime_error("Cannot create deck preferences directory");
    juce::Array<juce::var> rows;for(const auto value:values){if(!QuantizationSetting::valid(value))throw std::runtime_error("Invalid quantization preference");rows.add(value);}
    juce::TemporaryFile temporary(file);writeJson(temporary.getFile(),object({{"version",1},{"quantization",rows}}));
    if(!temporary.overwriteTargetFileWithTemporary())throw std::runtime_error("Cannot save deck preferences");
}
}
