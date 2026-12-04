#pragma once
#include "BoothAppearance.h"
#include <array>
#include <juce_gui_basics/juce_gui_basics.h>

namespace syzygy {
struct HarmonicKey {
    int number = 0;
    bool major = false;

    bool operator==(const HarmonicKey&) const = default;
    explicit operator bool() const { return number != 0; }
    juce::String label() const { return *this ? juce::String(number)+(major?"B":"A") : juce::String{}; }

    static HarmonicKey parse(juce::String text) {
        text=text.trim().replaceCharacter(0x266d,'b').replaceCharacter(0x266f,'#');
        if(text.isEmpty())return {};
        const auto first=juce::CharacterFunctions::toUpperCase(text[0]);
        if(juce::CharacterFunctions::isDigit(first)){
            const auto ring=juce::CharacterFunctions::toUpperCase(text.getLastCharacter());
            const auto digits=text.dropLastCharacters(1);
            if((ring!='A'&&ring!='B')||digits.isEmpty()||digits.length()>2||!digits.containsOnly("0123456789"))return {};
            const int n=digits.getIntValue();
            return n>=1&&n<=12?HarmonicKey{n,ring=='B'}:HarmonicKey{};
        }

        if(first<'A'||first>'G')return {};
        constexpr std::array<int,7> notes{9,11,0,2,4,5,7};
        int pitch=notes[static_cast<size_t>(first-'A')];
        int suffixStart=1;
        if(text.length()>1&&(text[1]=='#'||text[1]=='b')){
            pitch+=text[1]=='#'?1:-1;
            ++suffixStart;
        }
        const auto suffix=text.substring(suffixStart).trim();
        const bool minor=suffix=="m"||suffix.equalsIgnoreCase("min")||suffix.equalsIgnoreCase("minor");
        if(!minor&&suffix.isNotEmpty()&&suffix!="M"&&!suffix.equalsIgnoreCase("maj")&&!suffix.equalsIgnoreCase("major"))return {};
        // Pitch classes from C, in the same order as the local track analyzer.
        constexpr std::array<int,12> minorNumbers{5,12,7,2,9,4,11,6,1,8,3,10};
        constexpr std::array<int,12> majorNumbers{8,3,10,5,12,7,2,9,4,11,6,1};
        return {(minor?minorNumbers:majorNumbers)[static_cast<size_t>((pitch+12)%12)],!minor};
    }

    juce::Colour colour(const juce::Component* owner=nullptr) const {
        if(!*this)return owner?themeColour(*owner,ThemeRole::muted):juce::Colours::lightgrey;
        const auto index=static_cast<size_t>(ThemeRole::key1)+static_cast<size_t>(number-1);
        const auto hue=owner?themeColour(*owner,static_cast<ThemeRole>(index)):juce::Colour(themeSwatches[index].dark);
        if(major)return hue;
        const auto backdrop=owner?themeColour(*owner,ThemeRole::panel):juce::Colours::black;
        return hue.interpolatedWith(backdrop.contrasting(),.16f);
    }
};

enum class KeyMatch { none, compatible, exact };

inline KeyMatch matchHarmonicKey(HarmonicKey reference,HarmonicKey candidate) {
    if(!reference||!candidate)return KeyMatch::none;
    if(reference==candidate)return KeyMatch::exact;
    const int gap=std::abs(reference.number-candidate.number);
    return gap==0||(reference.major==candidate.major&&(gap==1||gap==11))
        ?KeyMatch::compatible:KeyMatch::none;
}
}
