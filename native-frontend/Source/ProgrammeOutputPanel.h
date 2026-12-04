#pragma once
#include "BoothAppearance.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include "EngineFileHost.h"
namespace syzygy {
class ProgrammeOutputPanel final : public juce::Component,private juce::Timer {
    juce::Label title,status,note;
    juce::TextEditor link;
    juce::TextButton enable{"Enable feed"},copy{"Copy audio link"};
public:
    std::function<juce::var()> readState;
    std::function<void(bool)> change;
    ProgrammeOutputPanel(){
        for(auto* c:std::initializer_list<juce::Component*>{&title,&status,&note,&link,&enable,&copy})addAndMakeVisible(c);
        title.setText("Programme for streaming",juce::dontSendNotification);title.setFont(juce::Font(juce::FontOptions(20.f,juce::Font::bold)));
        link.setReadOnly(true);link.setSelectAllWhenFocused(true);link.setTextToShowWhenEmpty("Enable the feed to get its local audio link",juce::Colours::grey);
        note.setText("Use this link as a network audio source in your streaming software on this computer.\n\nOnly the stereo programme is included. Private headphone CUE and your local master volume are excluded. Recording remains independent. Start audio before enabling the feed.",juce::dontSendNotification);
        note.setJustificationType(juce::Justification::topLeft);status.setJustificationType(juce::Justification::topLeft);
        enable.onClick=[this]{if(readState&&change)change(!static_cast<bool>(readState()["enabled"]));refresh();};
        copy.onClick=[this]{if(readState&&static_cast<bool>(readState()["enabled"]))juce::SystemClipboard::copyTextToClipboard(readState()["url"].toString());};
        setSize(560,320);
    }
    void refresh(){if(!readState)return;const auto s=readState();const bool on=s["enabled"],connected=s["connected"];
        enable.setButtonText(on?"Disable feed":"Enable feed");enable.setEnabled(on||static_cast<bool>(s["audioReady"]));copy.setEnabled(on);
        const auto next=on?s["url"].toString():juce::String{};if(link.getText()!=next)link.setText(next,false);
        status.setText((on?(connected?"Streaming stereo programme":"Waiting for your streaming software"):"Feed off")
            +(s["error"].toString().isEmpty()?juce::String{}:" / "+s["error"].toString()),juce::dontSendNotification);
    }
    void begin(){refresh();startTimer(500);}
    void end(){stopTimer();}
    juce::var report()const{
        bool contained=true;for(auto* c:std::initializer_list<const juce::Component*>{&title,&status,&note,&link,&enable,&copy})contained&=getLocalBounds().contains(c->getBounds())&&!c->getBounds().isEmpty();
        return object({{"contained",contained},{"copyEnabled",copy.isEnabled()},{"enableEnabled",enable.isEnabled()},{"polling",isTimerRunning()},{"status",status.getText()}});
    }
    void paint(juce::Graphics& g)override{g.fillAll(themeColour(*this,ThemeRole::panel));}
    void resized()override{
        auto a=getLocalBounds().reduced(22);title.setBounds(a.removeFromTop(32));a.removeFromTop(10);status.setBounds(a.removeFromTop(32));
        link.setBounds(a.removeFromTop(32));a.removeFromTop(10);auto buttons=a.removeFromTop(32);enable.setBounds(buttons.removeFromLeft(140));buttons.removeFromLeft(10);copy.setBounds(buttons.removeFromLeft(150));a.removeFromTop(12);note.setBounds(a);
    }
private:
    void timerCallback()override{if(!isShowing()){end();return;}refresh();}
};
class ProgrammeOutputWindow final : public juce::DocumentWindow {
public:
    ProgrammeOutputPanel* panel=nullptr;
    ProgrammeOutputWindow():DocumentWindow("OpenBooth programme output",juce::Colour(0xff17191b),DocumentWindow::closeButton){
        setUsingNativeTitleBar(true);panel=new ProgrammeOutputPanel;setContentOwned(panel,true);centreWithSize(560,320);setResizable(false,false);
    }
    void closeButtonPressed()override{panel->end();setVisible(false);}
};
}
