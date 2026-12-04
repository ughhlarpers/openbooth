#pragma once
#include "BoothAppearance.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <functional>
namespace syzygy {
class AudioPanel final : public juce::Component,private juce::Timer {
    juce::ComboBox& output;
    juce::ComboBox& routing;
    juce::TextButton& refreshDevices;
    juce::TextButton& enable;
    juce::Label title,outputLabel,routingLabel,status,note;
public:
    std::function<juce::var()> readState;
    AudioPanel(juce::ComboBox& device,juce::ComboBox& mode,juce::TextButton& scan,juce::TextButton& audio)
        :output(device),routing(mode),refreshDevices(scan),enable(audio){
        for(auto* c:std::initializer_list<juce::Component*>{&title,&outputLabel,&routingLabel,&status,&note,&output,&routing,&refreshDevices,&enable})addAndMakeVisible(c);
        title.setText("Audio",juce::dontSendNotification);title.setFont(juce::Font(juce::FontOptions(20.f,juce::Font::bold)));
        outputLabel.setText("Output device",juce::dontSendNotification);routingLabel.setText("Listening setup",juce::dontSendNotification);
        note.setText("The selected output opens on launch. To change the device or listening setup, disable audio here first.\n\nPrivate headphone CUE needs at least four output channels. Disabling audio stops local playback and recording; the room keeps running.",juce::dontSendNotification);
        note.setJustificationType(juce::Justification::topLeft);status.setJustificationType(juce::Justification::topLeft);
        refreshDevices.setButtonText("Refresh devices");setSize(520,410);
    }
    void begin(){refresh();startTimer(500);}
    void end(){stopTimer();}
    bool polling()const{return isTimerRunning();}
    void refresh(){
        if(!readState)return;const auto s=readState();const bool running=s["running"],ready=s["ready"];
        juce::String text=ready?"Audio ready / "+s["device"].toString():running?"Opening output...":"Audio off / press PLAY to start";
        const auto problem=s["outputProblem"].toString();
        if(!running&&problem.isNotEmpty())text=problem;
        if(ready){
            const int channels=s["channels"];
            text+=" / "+juce::String(static_cast<double>(s["rate"])/1000.,1)+" kHz";
            text+=channels>=4?"\nSpeakers 1-2 · headphones 3-4":"\nSpeakers 1-2 · private CUE needs outputs 3-4";
        }
        status.setText(text,juce::dontSendNotification);
    }
    juce::var report()const{
        auto* o=new juce::DynamicObject;const auto put=[o](const char* key,const juce::var& value){o->setProperty(key,value);};
        put("polling",polling());put("status",status.getText());put("device",output.getText());put("routing",routing.getSelectedId());put("deviceEnabled",output.isEnabled());put("routingEnabled",routing.isEnabled());put("refreshEnabled",refreshDevices.isEnabled());put("button",enable.getButtonText());
        bool contained=true;for(const auto* c:std::initializer_list<const juce::Component*>{&output,&routing,&refreshDevices,&enable,&note,&status})contained&=c->getParentComponent()==this&&getLocalBounds().contains(c->getBounds())&&!c->getBounds().isEmpty();put("contained",contained);return juce::var(o);
    }
    void paint(juce::Graphics& g)override{g.fillAll(themeColour(*this,ThemeRole::panel));}
    void resized()override{
        auto a=getLocalBounds().reduced(22);title.setBounds(a.removeFromTop(30));a.removeFromTop(14);
        outputLabel.setBounds(a.removeFromTop(22));output.setBounds(a.removeFromTop(32));a.removeFromTop(12);
        routingLabel.setBounds(a.removeFromTop(22));routing.setBounds(a.removeFromTop(32));a.removeFromTop(14);
        auto buttons=a.removeFromTop(34);enable.setBounds(buttons.removeFromLeft(160));buttons.removeFromLeft(10);refreshDevices.setBounds(buttons.removeFromLeft(150));a.removeFromTop(12);
        status.setBounds(a.removeFromTop(44));a.removeFromTop(6);note.setBounds(a);
    }
private:
    void timerCallback()override{if(!isShowing()){end();return;}refresh();}
};
class AudioWindow final : public juce::DocumentWindow {
public:
    AudioPanel* panel=nullptr;
    AudioWindow(juce::ComboBox& output,juce::ComboBox& routing,juce::TextButton& scan,juce::TextButton& audio)
        :DocumentWindow("OpenBooth audio",juce::Colour(0xff17191b),DocumentWindow::closeButton){
        setUsingNativeTitleBar(true);panel=new AudioPanel(output,routing,scan,audio);setContentOwned(panel,true);setResizable(false,false);centreWithSize(520,410);
    }
    void closeButtonPressed()override{panel->end();setVisible(false);}
};
}
