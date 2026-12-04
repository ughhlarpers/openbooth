#pragma once
#include "BoothAppearance.h"
#include <juce_gui_extra/juce_gui_extra.h>

namespace syzygy {
class AppearancePanel final : public juce::Component, private juce::ChangeListener {
public:
    juce::TextButton dark{"Dark"}, light{"Light"}, resetColour{"Reset color"}, resetTheme{"Reset theme"};
    juce::ComboBox role;
    juce::ColourSelector picker{juce::ColourSelector::showColourAtTop|juce::ColourSelector::showSliders|juce::ColourSelector::showColourspace};
    std::function<void(bool)> switchMode;
    std::function<void(ThemeRole,juce::Colour)> editColour;
    std::function<void(ThemeRole)> clearColour;
    std::function<void()> clearTheme;
    std::function<juce::Colour(ThemeRole)> currentColour;

    AppearancePanel(){
        for(auto* child:std::initializer_list<juce::Component*>{&dark,&light,&role,&picker,&resetColour,&resetTheme})
            addAndMakeVisible(child);
        role.setTitle("Color to customize");
        for(size_t i=0;i<themeSwatches.size();++i)role.addItem(themeSwatches[i].name,static_cast<int>(i)+1);
        role.setSelectedId(1,juce::dontSendNotification);
        role.onChange=[this]{refreshPicker();};
        dark.onClick=[this]{if(switchMode)switchMode(false);};
        light.onClick=[this]{if(switchMode)switchMode(true);};
        resetColour.onClick=[this]{if(clearColour)clearColour(selectedRole());};
        resetTheme.onClick=[this]{if(clearTheme)clearTheme();};
        picker.addChangeListener(this);
        setSize(388,444);
    }
    ~AppearancePanel() override { picker.removeChangeListener(this); }

    void refresh(bool isLight){
        dark.setToggleState(!isLight,juce::dontSendNotification);
        light.setToggleState(isLight,juce::dontSendNotification);
        picker.setColour(juce::ColourSelector::backgroundColourId,themeColour(*this,ThemeRole::panel));
        picker.setColour(juce::ColourSelector::labelTextColourId,themeColour(*this,ThemeRole::text));
        refreshPicker();
    }

    void paint(juce::Graphics& g) override {g.fillAll(themeColour(*this,ThemeRole::panel));}
    void resized() override {
        auto area=getLocalBounds().reduced(14);
        auto mode=area.removeFromTop(32);
        dark.setBounds(mode.removeFromLeft(mode.getWidth()/2).reduced(2));
        light.setBounds(mode.reduced(2));
        area.removeFromTop(10);
        role.setBounds(area.removeFromTop(30));
        area.removeFromTop(8);
        auto buttons=area.removeFromBottom(32);
        resetColour.setBounds(buttons.removeFromLeft(buttons.getWidth()/2).reduced(2));
        resetTheme.setBounds(buttons.reduced(2));
        picker.setBounds(area);
    }
private:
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
        centreWithSize(388,444);
    }
    void closeButtonPressed() override {setVisible(false);}
};
}
