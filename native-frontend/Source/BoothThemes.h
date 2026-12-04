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

struct WaveformPreset {
    const char* name;
    std::array<juce::uint32,3> dark, light;
    bool preferImportedRgb=false;
    bool tintImportedRgb=true;
};
inline constexpr std::array<WaveformPreset,9> waveformPresets{{
    {"Classic",{},{}},
    {"Ocean",{0xff127bdf,0xff1ddbb6,0xffd3f6ff},{0xff14499e,0xff007968,0xff477595}},
    {"Ember",{0xffd44639,0xffffae41,0xffffefb2},{0xffa52526,0xffa55a0b,0xff755138}},
    {"Aurora",{0xff754ce0,0xffed65b4,0xff91ffdc},{0xff592ea1,0xff9c2366,0xff0b735d}},
    {"Spectrum",{0xff328df8,0xffedbb43,0xffef6f95},{0xff1e5195,0xff8b5500,0xff9a3655}},
    {"Monochrome",{0xff89939d,0xffc4ccd4,0xfff4f7fa},{0xff465264,0xff5d6877,0xff253242}},
    {"RGB",{0xfff06057,0xff5ae093,0xff5c9cff},{0xffae2a28,0xff22784e,0xff205daf},true,false},
    {"3Band",{0xff126ee5,0xffdfa346,0xfffbf1db},{0xff18488a,0xffa86000,0xff546576},false,false},
    {"Blue",{0xff1d68df,0xff378fff,0xff84bbff},{0xff143c85,0xff195ea8,0xff3d76b5}}
}};

inline void applyWaveformPreset(BoothAppearance& appearance,size_t index){
    auto& palette=appearance.active();
    const auto first=static_cast<size_t>(ThemeRole::waveLow);
    constexpr auto imported=static_cast<size_t>(ThemeRole::importedWaveTint);
    const auto& preset=waveformPresets[index];
    appearance.preferImportedRgb[appearance.light?1:0]=preset.preferImportedRgb;
    if(index==0){
        std::fill_n(palette.begin()+first,7,0u);
        palette[imported]=0;
        return;
    }
    const auto& triplet=appearance.light?preset.light:preset.dark;
    const juce::Colour low(triplet[0]),mid(triplet[1]),high(triplet[2]);
    const std::array colors{low,mid,high,low.interpolatedWith(mid,.5f),
        low.interpolatedWith(high,.5f),mid.interpolatedWith(high,.5f),
        mid.interpolatedWith(high,.66f).interpolatedWith(low,.25f)};
    for(size_t i=0;i<colors.size();++i)palette[first+i]=colors[i].getARGB();
    palette[imported]=preset.tintImportedRgb?mid.getARGB():0;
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
        const auto source=data[mode==0?"darkPrefersRgb":"lightPrefersRgb"];
        if(!source.isVoid()&&!source.isBool())throw std::runtime_error("The waveform source preference is invalid");
        result.appearance.preferImportedRgb[mode]=source.isBool()&&static_cast<bool>(source);
        const auto encoded=data[mode==0?"darkColors":"lightColors"];
        const auto* colours=encoded.getArray();
        if(!colours||colours->size()<static_cast<int>(ThemeRole::importedWaveTint)
            ||colours->size()>static_cast<int>(themeSwatches.size()))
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
        {"darkPrefersRgb",theme.appearance.preferImportedRgb[0]},{"lightPrefersRgb",theme.appearance.preferImportedRgb[1]},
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
