#pragma once
#include "BoothThemes.h"
#include <juce_gui_extra/juce_gui_extra.h>

namespace syzygy {
class AppearancePanel final : public juce::Component, private juce::ChangeListener {
public:
    juce::TextButton dark{"Dark"}, light{"Light"}, resetColour{"Reset color"}, resetTheme{"Reset theme"};
    juce::TextButton save{"Save theme"}, importFile{"Import"}, exportFile{"Export"};
    juce::ComboBox themes, waveforms, role;
    juce::TextEditor name;
    juce::Label status;
    std::function<void(const NamedTheme&)> selectTheme;
    std::function<void()> saveTheme, importTheme, exportTheme;
    std::function<void(size_t)> selectWaveform;
    juce::ColourSelector picker{juce::ColourSelector::showColourAtTop|juce::ColourSelector::showSliders|juce::ColourSelector::showColourspace};
    std::function<void(bool)> switchMode;
    std::function<void(ThemeRole,juce::Colour)> editColour;
    std::function<void(ThemeRole)> clearColour;
    std::function<void()> clearTheme;
    std::function<juce::Colour(ThemeRole)> currentColour;

    AppearancePanel(){
        for(auto* child:std::initializer_list<juce::Component*>{&dark,&light,&themes,&name,&save,&importFile,&exportFile,&status,&waveforms,&role,&picker,&resetColour,&resetTheme})
            addAndMakeVisible(child);
        themes.setTitle("Theme presets and saved themes");
        themes.setTextWhenNothingSelected("Choose a preset or saved theme");
        themes.onChange=[this]{
            const auto id=themes.getSelectedId();
            if(id<=0)return;
            const auto index=static_cast<size_t>(id-1);
            const auto theme=index<themePresets.size()?makeThemePreset(index):savedThemes.at(index-themePresets.size());
            name.setText(theme.name,false);
            if(selectTheme)selectTheme(theme);
            status.setText("Applied "+theme.name,juce::dontSendNotification);
        };
        name.setTitle("Theme name");
        name.setInputRestrictions(64);
        save.onClick=[this]{if(saveTheme)saveTheme();};
        importFile.onClick=[this]{if(importTheme)importTheme();};
        exportFile.onClick=[this]{if(exportTheme)exportTheme();};
        reloadThemes();
        waveforms.setTitle("Waveform color presets");
        waveforms.setTextWhenNothingSelected("Choose a waveform palette");
        for(size_t i=0;i<waveformPresets.size();++i)
            waveforms.addItem(waveformPresets[i].name,static_cast<int>(i)+1);
        waveforms.onChange=[this]{
            const int id=waveforms.getSelectedId();
            if(id<=0||!selectWaveform)return;
            const auto index=static_cast<size_t>(id-1);
            selectWaveform(index);
            status.setText("Waveforms: "+juce::String(waveformPresets[index].name),juce::dontSendNotification);
            waveforms.setSelectedId(0,juce::dontSendNotification);
        };
        role.setTitle("Color to customize");
        for(size_t i=0;i<themeSwatches.size();++i)role.addItem(themeSwatches[i].name,static_cast<int>(i)+1);
        role.setSelectedId(1,juce::dontSendNotification);
        role.onChange=[this]{refreshPicker();};
        dark.onClick=[this]{if(switchMode)switchMode(false);};
        light.onClick=[this]{if(switchMode)switchMode(true);};
        resetColour.onClick=[this]{if(clearColour)clearColour(selectedRole());};
        resetTheme.onClick=[this]{if(clearTheme)clearTheme();};
        picker.addChangeListener(this);
        setSize(416,578);
    }
    ~AppearancePanel() override { picker.removeChangeListener(this); }

    void reloadThemes(){
        savedThemes=loadSavedThemes();
        themes.clear(juce::dontSendNotification);
        themes.addSectionHeading("Presets");
        for(size_t i=0;i<themePresets.size();++i)themes.addItem(themePresets[i].name,static_cast<int>(i)+1);
        if(!savedThemes.empty()){
            themes.addSectionHeading("Saved themes");
            for(size_t i=0;i<savedThemes.size();++i)
                themes.addItem(savedThemes[i].name,static_cast<int>(themePresets.size()+i+1));
        }
    }

    void refresh(bool isLight){
        dark.setToggleState(!isLight,juce::dontSendNotification);
        light.setToggleState(isLight,juce::dontSendNotification);
        picker.setColour(juce::ColourSelector::backgroundColourId,themeColour(*this,ThemeRole::panel));
        picker.setColour(juce::ColourSelector::labelTextColourId,themeColour(*this,ThemeRole::text));
        name.setTextToShowWhenEmpty("Name this theme",themeColour(*this,ThemeRole::muted));
        refreshPicker();
    }

    void paint(juce::Graphics& g) override {g.fillAll(themeColour(*this,ThemeRole::panel));}
    void resized() override {
        auto area=getLocalBounds().reduced(14);
        auto mode=area.removeFromTop(32);
        dark.setBounds(mode.removeFromLeft(mode.getWidth()/2).reduced(2));
        light.setBounds(mode.reduced(2));
        area.removeFromTop(10);
        themes.setBounds(area.removeFromTop(30));
        area.removeFromTop(6);
        auto actions=area.removeFromTop(30);
        exportFile.setBounds(actions.removeFromRight(63).reduced(2,0));
        importFile.setBounds(actions.removeFromRight(63).reduced(2,0));
        save.setBounds(actions.removeFromRight(85).reduced(2,0));
        name.setBounds(actions.reduced(2,0));
        status.setBounds(area.removeFromTop(23));
        waveforms.setBounds(area.removeFromTop(28));
        area.removeFromTop(6);
        role.setBounds(area.removeFromTop(30));
        area.removeFromTop(8);
        auto buttons=area.removeFromBottom(32);
        resetColour.setBounds(buttons.removeFromLeft(buttons.getWidth()/2).reduced(2));
        resetTheme.setBounds(buttons.reduced(2));
        picker.setBounds(area);
    }
private:
    std::vector<NamedTheme> savedThemes;
    ThemeRole selectedRole() const {return static_cast<ThemeRole>(juce::jmax(0,role.getSelectedItemIndex()));}
    void refreshPicker(){if(currentColour)picker.setCurrentColour(currentColour(selectedRole()),juce::dontSendNotification);}
    void changeListenerCallback(juce::ChangeBroadcaster*) override {
        if(editColour&&currentColour&&picker.getCurrentColour()!=currentColour(selectedRole()))
            editColour(selectedRole(),picker.getCurrentColour());
    }
};

class AppearanceWindow final : public juce::DocumentWindow {
public:
    AppearancePanel* panel=new AppearancePanel;
    AppearanceWindow():DocumentWindow("OpenBooth Appearance",juce::Colour(0xff17191b),DocumentWindow::closeButton){
        setContentOwned(panel,true);
        centreWithSize(416,578);
    }
    void closeButtonPressed() override {setVisible(false);}
};
}
