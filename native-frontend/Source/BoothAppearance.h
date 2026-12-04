#pragma once
#include "BoothViewPreferences.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace syzygy {
enum class ThemeRole {
    background, ribbon, panel, raised, control, well, border, text, muted, accent, selection,
    knob, knobRing, waveform, beat, downbeat, playhead, loop,
    waveLow, waveMid, waveHigh, waveLowMid, waveLowHigh, waveMidHigh, waveAll,
    deckA, deckB, deckC, deckD, meterLow, meterHigh, warning, clip,
    cueA, cueB, cueC, cueD, cueE, cueF, cueG, cueH,
    key1, key2, key3, key4, key5, key6, key7, key8, key9, key10, key11, key12, importedWaveTint, count
};

struct ThemeSwatch { const char* name; juce::uint32 dark, light; };
inline constexpr std::array<ThemeSwatch,static_cast<size_t>(ThemeRole::count)> themeSwatches{{
    {"Window background",0xff0e0f10,0xffe3e7ec}, {"Ribbon",0xff191a1c,0xfff6f8fa},
    {"Decks and panels",0xff17191b,0xfffcfdfe}, {"Raised surfaces",0xff1c1d1f,0xffedf0f4},
    {"Buttons",0xff242526,0xffdee5ed}, {"Control tracks",0xff080a0c,0xffcdd5df},
    {"Borders",0xff343637,0xffb8c4d1}, {"Text",0xffe7e7e7,0xff202934},
    {"Secondary text",0xffa7adb4,0xff4b586a}, {"Accent",0xff7be0bd,0xff10685b},
    {"Selected rows",0xff334337,0xffd1e8e2}, {"Knob face",0xff303235,0xffe2e8ef},
    {"Knob ring",0xff424953,0xffaab8c7}, {"Waveform background",0xff080a0c,0xfff0f4f8},
    {"Beat grid",0xff7c828b,0xff8a94a1}, {"Downbeat",0xffed4b43,0xffa52f29},
    {"Playhead",0xffffffff,0xff22364e}, {"Loop highlight",0xffff8b28,0xffad5012},
    {"Waveform bass",0xff004ee0,0xff1748b2}, {"Waveform mids",0xffffa300,0xffaa5500},
    {"Waveform treble",0xffffffff,0xff41455a}, {"Waveform bass + mids",0xffb16200,0xff995423},
    {"Waveform bass + treble",0xffbbccf5,0xff574599}, {"Waveform mids + treble",0xfffff0d5,0xff874c52},
    {"Waveform three-band overlap",0xfff4ead5,0xff2c3547},
    {"Deck A",0xffe95049,0xffa52e2a}, {"Deck B",0xffe6c94c,0xff7b5a00},
    {"Deck C",0xff58b6d2,0xff006883}, {"Deck D",0xffa788cf,0xff68429b},
    {"Meter signal",0xff45bf83,0xff0e8d5f}, {"Meter strong signal",0xff78d895,0xff1a9c69},
    {"Warning and meter peak",0xffecc35d,0xffa55a08}, {"Clip and error",0xfffa6256,0xffb52027},
    {"Hot cue A",0xffe7463d,0xffe7463d}, {"Hot cue B",0xfff28c32,0xfff28c32},
    {"Hot cue C",0xffffd85a,0xffffd85a}, {"Hot cue D",0xfff2e9c8,0xfff2e9c8},
    {"Hot cue E",0xff5db1d1,0xff5db1d1}, {"Hot cue F",0xff3567ad,0xff3567ad},
    {"Hot cue G",0xff65528d,0xff65528d}, {"Hot cue H",0xff4e8b78,0xff4e8b78},
    {"Camelot 1",0xff85f3b9,0xff17613d}, {"Camelot 2",0xff9af091,0xff2e622c},
    {"Camelot 3",0xffb7e578,0xff4c640f}, {"Camelot 4",0xffd8d57f,0xff6e5e0e},
    {"Camelot 5",0xfff5ae8a,0xff8f421d}, {"Camelot 6",0xfffa8d95,0xffa0283c},
    {"Camelot 7",0xffee8ab4,0xff922958}, {"Camelot 8",0xffd58de0,0xff723587},
    {"Camelot 9",0xffbc97f5,0xff5d4194}, {"Camelot 10",0xffaaadf7,0xff3d4e9a},
    {"Camelot 11",0xff93caf9,0xff195c96}, {"Camelot 12",0xff83eaf0,0xff0b6573},
    {"Imported RGB waveform tint",0xff76a9ff,0xff195c96}
}};

inline int themeColourId(ThemeRole role) noexcept { return 0x29a0000 + static_cast<int>(role); }
inline juce::Colour themeColour(const juce::Component& component,ThemeRole role) {
    const auto id=themeColourId(role);
    const auto& look=component.getLookAndFeel();
    return look.isColourSpecified(id)?look.findColour(id)
        :juce::Colour(themeSwatches[static_cast<size_t>(role)].dark);
}

inline juce::Colour themedCueColour(const juce::Component& component,size_t index,juce::Colour imported) {
    const auto role=static_cast<ThemeRole>(static_cast<size_t>(ThemeRole::cueA)+index);
    const auto& look=component.getLookAndFeel();
    const auto tint=look.isColourSpecified(themeColourId(role))?look.findColour(themeColourId(role)):juce::Colour{};
    return tint.isTransparent()?imported:tint;
}

struct BoothAppearance {
    using Overrides=std::array<juce::uint32,themeSwatches.size()>;
    bool light=false;
    std::array<Overrides,2> overrides{};
    std::array<bool,2> preferImportedRgb{};
    Overrides& active() noexcept { return overrides[light?1:0]; }
    const Overrides& active() const noexcept { return overrides[light?1:0]; }
    juce::Colour colour(ThemeRole role) const {
        const auto i=static_cast<size_t>(role);
        const auto& swatch=themeSwatches[i];
        const auto chosen=overrides[light?1:0][i];
        return juce::Colour(chosen?chosen:light?swatch.light:swatch.dark);
    }
};

inline juce::File boothAppearanceFile() {
    return boothViewPreferencesFile().getSiblingFile("booth-appearance-v1.json");
}

inline BoothAppearance readBoothAppearance(const juce::File& file) {
    BoothAppearance appearance;
    try {
        if(!file.existsAsFile()||file.getSize()>8192)return appearance;
        const auto data=readJson(file);
        if(!data["version"].isInt()||static_cast<int>(data["version"])!=1)return appearance;
        appearance.light=data["light"].isBool()&&static_cast<bool>(data["light"]);
        for(size_t mode=0;mode<appearance.preferImportedRgb.size();++mode){
            const auto value=data[mode==0?"darkPrefersRgb":"lightPrefersRgb"];
            appearance.preferImportedRgb[mode]=value.isBool()&&static_cast<bool>(value);
        }
        for(size_t mode=0;mode<appearance.overrides.size();++mode){
            const auto modeColours=data[mode==0?"darkColors":"lightColors"];
            if(const auto* colours=modeColours.getArray())
                for(int i=0;i<juce::jmin(colours->size(),static_cast<int>(themeSwatches.size()));++i){
                    const auto& value=colours->getReference(i);
                    if(value.isInt()&&static_cast<int>(value)>=0&&static_cast<int>(value)<=0xffffff)
                        appearance.overrides[mode][static_cast<size_t>(i)]=0xff000000u|static_cast<juce::uint32>(static_cast<int>(value));
                }
        }
    }catch(const std::exception&) {}
    return appearance;
}

inline juce::var encodePalette(const BoothAppearance::Overrides& palette){
    juce::Array<juce::var> colours;
    for(auto value:palette)colours.add(value?juce::var(static_cast<int>(value&0xffffffu)):juce::var{});
    return juce::var(colours);
}

inline void saveBoothAppearance(const juce::File& file,const BoothAppearance& appearance) {
    if(file.getParentDirectory().createDirectory().failed())throw std::runtime_error("Cannot create the Appearance settings folder");
    juce::TemporaryFile staged(file);
    writeJson(staged.getFile(),object({{"version",1},{"light",appearance.light},
        {"darkColors",encodePalette(appearance.overrides[0])},{"lightColors",encodePalette(appearance.overrides[1])},
        {"darkPrefersRgb",appearance.preferImportedRgb[0]},{"lightPrefersRgb",appearance.preferImportedRgb[1]}}));
    if(!staged.overwriteTargetFileWithTemporary())throw std::runtime_error("Cannot save Appearance settings");
}
}
