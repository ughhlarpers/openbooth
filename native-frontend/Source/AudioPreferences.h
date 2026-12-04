#pragma once
#include "EngineFileHost.h"

namespace syzygy {
struct AudioPreferences {
    juce::String device;
    bool privateCue = true;
    bool automatic = true;
};

inline juce::File audioPreferencesFile() {
    const auto home=juce::SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME","");
    const auto profile=home.isEmpty()?juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory):juce::File(home);
    return profile.getChildFile("SyzygyNativePreview/audio-output-v1.json");
}

inline AudioPreferences readAudioPreferences() {
    const auto file=audioPreferencesFile();
    try{
        if(!file.existsAsFile()||file.getSize()>8192)return {};
        const auto value=readJson(file);
        if(!value["version"].isInt()||static_cast<int>(value["version"])!=1
           ||!value["device"].isString()||!value["privateCue"].isBool())return {};
        const auto name=value["device"].toString();
        if(name.length()>512||name.containsAnyOf("\r\n"))return {};
        return {name,static_cast<bool>(value["privateCue"]),value["automatic"]==juce::var(true)};
    }catch(const std::exception&){return {};}
}

inline void saveAudioPreferences(const AudioPreferences& preferences) {
    const auto file=audioPreferencesFile();
    if(file.getParentDirectory().createDirectory().failed())throw std::runtime_error("Cannot create the audio preferences folder");
    juce::TemporaryFile staged(file);
    writeJson(staged.getFile(),object({{"version",1},{"device",preferences.device},{"privateCue",preferences.privateCue},{"automatic",preferences.automatic}}));
    if(!staged.overwriteTargetFileWithTemporary())throw std::runtime_error("Cannot save the audio setup");
}
}
