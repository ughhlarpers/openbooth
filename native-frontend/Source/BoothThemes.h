#pragma once
#include "BoothAppearance.h"
#include <optional>

namespace syzygy {
struct NamedTheme {
    juce::String name;
    BoothAppearance appearance;
};

struct ThemePreset {
    const char* name;
    bool light;
    juce::uint32 darkBase, darkAccent, lightBase, lightAccent;
};

inline constexpr std::array<ThemePreset,9> themePresets{{
    {"OpenBooth",false,0,0,0,0},
    {"Midnight",false,0xff141d2e,0xff7caeff,0xffdbe6f7,0xff234ca0},
    {"Radar",false,0xff11231d,0xff96ec9f,0xffe0f0e2,0xff1f6839},
    {"Copper",false,0xff2c211b,0xfff5af7b,0xfff1e3d7,0xff934919},
    {"Ultraviolet",false,0xff261e35,0xffd4aaff,0xffebe2fb,0xff69369b},
    {"Rosewood",false,0xff2f1d28,0xfff49dbf,0xfff5e2ea,0xff9d345d},
    {"Arctic",true,0xff13252a,0xff7ddfec,0xffdff0f4,0xff126073},
    {"Daylight",true,0xff28261f,0xffe7c677,0xfff3ecdb,0xff71520e},
    {"High Contrast",false,0xff0a0b0d,0xfff8e65a,0xfff1f2f4,0xff222b46}
}};

inline NamedTheme makeThemePreset(size_t index){
    using R=ThemeRole;
    const auto& preset=themePresets[index];
    NamedTheme theme{preset.name,{}};
    if(index==0)return theme;
    for(size_t i=0;i<2;++i){
        theme.appearance.light=i==1;
        auto& palette=theme.appearance.active();
        const auto base=juce::Colour(i==0?preset.darkBase:preset.lightBase);
        const auto accent=juce::Colour(i==0?preset.darkAccent:preset.lightAccent);
        const auto shade=i==0?juce::Colours::black:juce::Colours::white;
        const auto set=[&](R role,juce::Colour colour){palette[static_cast<size_t>(role)]=colour.getARGB();};
        set(R::background,base.interpolatedWith(i==0?juce::Colours::black:juce::Colours::grey,i==0?.45f:.16f));
        set(R::ribbon,base.interpolatedWith(shade,.18f));
        set(R::panel,base.interpolatedWith(shade,.65f));
        set(R::raised,base.interpolatedWith(shade,.33f));
        set(R::control,base.interpolatedWith(shade,i==0?.0f:.12f));
        set(R::well,base.interpolatedWith(juce::Colours::black,i==0?.56f:.14f));
        set(R::border,base.interpolatedWith(i==0?juce::Colours::white:juce::Colours::black,.26f));
        set(R::knob,base.interpolatedWith(i==0?juce::Colours::white:juce::Colours::black,.13f));
        set(R::knobRing,base.interpolatedWith(i==0?juce::Colours::white:juce::Colours::black,.29f));
        set(R::accent,accent);
        set(R::selection,base.interpolatedWith(accent,i==0?.28f:.20f));
        set(R::waveform,base.interpolatedWith(shade,.70f));
        set(R::playhead,accent);
    }
    theme.appearance.light=preset.light;
    return theme;
}

inline constexpr size_t maxSavedThemes=64;
inline juce::File themesFolder(){return boothAppearanceFile().getSiblingFile("themes");}

inline juce::String validatedThemeName(juce::String name){
    name=name.trim();
    if(name.isEmpty()||name.length()>64||name.containsAnyOf("\r\n\t\0"))
        throw std::runtime_error("Enter a theme name from 1 to 64 characters");
    return name;
}

inline NamedTheme readTheme(const juce::File& file){
    if(!file.existsAsFile()||file.getSize()>16384)
        throw std::runtime_error("That OpenBooth theme is missing or too large");
    const auto data=readJson(file);
    if(data["format"].toString()!="openbooth-theme"||!data["version"].isInt()
        ||static_cast<int>(data["version"])!=1||!data["name"].isString()||!data["light"].isBool())
        throw std::runtime_error("Choose a valid OpenBooth theme file");
    NamedTheme result{validatedThemeName(data["name"].toString()),{}};
    result.appearance.light=static_cast<bool>(data["light"]);
    for(size_t mode=0;mode<result.appearance.overrides.size();++mode){
        const auto encoded=data[mode==0?"darkColors":"lightColors"];
        const auto* colours=encoded.getArray();
        if(!colours||colours->size()!=static_cast<int>(themeSwatches.size()))
            throw std::runtime_error("The theme is missing palette colors");
        for(int i=0;i<colours->size();++i){
            const auto& value=colours->getReference(i);
            if(value.isVoid())continue;
            if(!value.isInt()||static_cast<int>(value)<0||static_cast<int>(value)>0xffffff)
                throw std::runtime_error("The theme includes an invalid RGB color");
            result.appearance.overrides[mode][static_cast<size_t>(i)]
                =0xff000000u|static_cast<juce::uint32>(static_cast<int>(value));
        }
    }
    return result;
}

inline void writeTheme(const juce::File& file,const NamedTheme& theme){
    const auto name=validatedThemeName(theme.name);
    if(file.getParentDirectory().createDirectory().failed())
        throw std::runtime_error("Cannot create the theme folder");
    juce::TemporaryFile staged(file);
    writeJson(staged.getFile(),object({{"format","openbooth-theme"},{"version",1},{"name",name},
        {"light",theme.appearance.light},{"darkColors",encodePalette(theme.appearance.overrides[0])},
        {"lightColors",encodePalette(theme.appearance.overrides[1])}}));
    if(!staged.overwriteTargetFileWithTemporary())throw std::runtime_error("Cannot write the theme file");
}

inline std::vector<NamedTheme> loadSavedThemes(){
    std::vector<NamedTheme> themes;
    for(const auto& item:juce::RangedDirectoryIterator(themesFolder(),false,"*.openbooththeme",
            juce::File::findFiles,juce::File::FollowSymlinks::no)){
        if(themes.size()==maxSavedThemes)break;
        try{themes.push_back(readTheme(item.getFile()));}catch(const std::exception&) {}
    }
    std::stable_sort(themes.begin(),themes.end(),[](const NamedTheme& a,const NamedTheme& b){
        return a.name.compareIgnoreCase(b.name)<0;
    });
    return themes;
}

inline void saveNamedTheme(const NamedTheme& theme){
    const auto folder=themesFolder();
    if(folder.getNumberOfChildFiles(juce::File::findFiles,"*.openbooththeme")>=static_cast<int>(maxSavedThemes))
        throw std::runtime_error("The local theme library is full. Export the current theme instead.");
    writeTheme(folder.getChildFile(juce::Uuid().toString()+".openbooththeme"),theme);
}
}
