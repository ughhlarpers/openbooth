#pragma once
#include "EngineFileHost.h"

namespace syzygy {
struct BoothViewPreferences {
    enum Section { metadata=1, transport=2, pads=4, tempo=8, overviewOnTop=16 };
    static constexpr int full=metadata|transport|pads|tempo;
    static constexpr int compact=transport|tempo;
    static constexpr int controller=metadata|overviewOnTop;
    int deckCount=0;
    int sections=compact;
    int accent=0;
    int waveform=0;
    bool zoomButtons=true;
    int autoCueDecks=0;

    bool shows(Section section) const noexcept {return (sections&section)!=0;}
    bool operator==(const BoothViewPreferences&) const = default;
};

inline juce::File boothViewPreferencesFile() {
    const auto home=juce::SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME","");
    const auto profile=home.isEmpty()?juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory):juce::File(home);
    return profile.getChildFile("SyzygyNativePreview/booth-view-v1.json");
}

inline BoothViewPreferences readBoothView(const juce::File& file) {
    try {
        if(!file.existsAsFile()||file.getSize()>4096)return {};
        const auto data=readJson(file);
        if(!data["version"].isInt()||static_cast<int>(data["version"])!=1||
           !data["decks"].isInt()||!data["sections"].isInt()||!data["accent"].isInt())return {};
        const auto waveform=data["waveform"];
        if(!waveform.isVoid()&&!waveform.isInt())return {};
        const auto zoom=data["zoomButtons"];
        if(!zoom.isVoid()&&!zoom.isBool())return {};
        const BoothViewPreferences view{data["decks"],data["sections"],data["accent"],static_cast<int>(waveform),
            zoom.isVoid()||static_cast<bool>(zoom),data["autoCueDecks"].isInt()?static_cast<int>(data["autoCueDecks"])&15:0};
        if((view.deckCount!=0&&view.deckCount!=1&&view.deckCount!=2&&view.deckCount!=4)||
           (view.sections&~31)!=0||view.accent<0||view.accent>3||view.waveform<0||view.waveform>2)return {};
        return view;
    } catch(const std::exception&) {return {};}
}

inline void saveBoothView(const juce::File& file,const BoothViewPreferences& view) {
    if(file.getParentDirectory().createDirectory().failed())throw std::runtime_error("Cannot create the View settings folder");
    juce::TemporaryFile staged(file);
    writeJson(staged.getFile(),object({{"version",1},{"decks",view.deckCount},{"sections",view.sections},{"accent",view.accent},{"waveform",view.waveform},{"zoomButtons",view.zoomButtons},{"autoCueDecks",view.autoCueDecks}}));
    if(!staged.overwriteTargetFileWithTemporary())throw std::runtime_error("Cannot save View settings");
}
}
