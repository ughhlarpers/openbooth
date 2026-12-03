#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
#include "EngineFileHost.h"
namespace syzygy {
class RoomPanel final : public juce::Component, private juce::Timer {
    juce::Label title,nameLabel,codeLabel,serviceLabel,roomLabel,connection,people,note;
    juce::TextButton advanced{"Self-hosted service"};
    juce::String message;
    bool expanded=false;
    void timerCallback()override{refresh();}
    void request(const char* mode){
        auto name=djName.getText().trim().substring(0,32);if(name.isEmpty())name="DJ";
        const auto endpoint=service.getText().trim();if(endpoint.containsChar('@')){showMessage("Use a service address without embedded credentials");return;}
        const auto code=roomCode.getText().trim().toUpperCase().removeCharacters(" -");
        if(juce::String(mode)=="join"&&(code.length()!=10||code.containsAnyOf("abcdefghijklmnopqrstuvwxyz01")||code.retainCharacters("ABCDEFGHIJKLMNOPQRSTUVWXYZ23456789")!=code)){showMessage("Enter the ten-character room code");return;}
        const auto config=object({{"service",endpoint},{"mode",mode},{"name",name},{"code",code}});
        if(enter&&enter(config)){message.clear();note.setText("Headphone CUE stays private. Room entry uses paused decks.",juce::dontSendNotification);}refresh();
    }
public:
    juce::TextEditor djName,roomCode,service;
    juce::TextButton host{"Host room"},join{"Join room"},leave{"Leave room"},copy{"Copy code"};
    std::function<bool(const juce::var&)> enter;
    std::function<bool()> exit;
    std::function<juce::var()> state;
    std::function<void(int)> heightChanged;
    RoomPanel(){
        for(auto* c:std::initializer_list<juce::Component*>{&title,&nameLabel,&codeLabel,&serviceLabel,&roomLabel,&connection,&people,&note,&djName,&roomCode,&service,&host,&join,&leave,&copy,&advanced})addAndMakeVisible(c);
        title.setText("Shared booth",juce::dontSendNotification);nameLabel.setText("DJ name",juce::dontSendNotification);codeLabel.setText("Room code",juce::dontSendNotification);serviceLabel.setText("Service address",juce::dontSendNotification);
        title.setFont(juce::Font(juce::FontOptions(18.f)));roomLabel.setFont(juce::Font(juce::FontOptions(21.f)));note.setFont(juce::Font(juce::FontOptions(12.f)));note.setText("Headphone CUE stays private. Room entry uses paused decks.",juce::dontSendNotification);
        djName.setInputRestrictions(32);roomCode.setInputRestrictions(14,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz23456789 -");service.setInputRestrictions(512);roomCode.setTextToShowWhenEmpty("Enter a room code",juce::Colours::grey);
        host.onClick=[this]{request("host");};join.onClick=[this]{request("join");};leave.onClick=[this]{if(exit&&exit())message.clear();refresh();};copy.onClick=[this]{const auto r=state?state():juce::var{};const auto code=r["room"].toString();if(code.isNotEmpty())juce::SystemClipboard::copyTextToClipboard(code);};
        advanced.onClick=[this]{expanded=!expanded;resized();if(heightChanged)heightChanged(expanded?430:350);};setSize(470,350);resized();
    }
    void showMessage(const juce::String& text){message=text;note.setText(message,juce::dontSendNotification);}
    void begin(){refresh();startTimer(500);}
    void end(){stopTimer();}
    bool polling()const{return isTimerRunning();}
    juce::String connectionText()const{return connection.getText();}
    void refresh(){
        const auto r=state?state():object({{"phase","offline"}});const auto phase=r["phase"].toString();const bool active=phase!="offline",connected=phase=="joined";
        host.setEnabled(!active);join.setEnabled(!active);djName.setEnabled(!active);roomCode.setEnabled(!active);service.setEnabled(!active);leave.setEnabled(active);copy.setEnabled(active&&r["room"].toString().isNotEmpty());leave.setButtonText(phase=="preparing"?"Cancel":phase=="failed"?"Back to Solo":"Leave room");
        roomLabel.setText(active?r["room"].toString():juce::String("-"),juce::dontSendNotification);
        const auto path=r["transportPath"].toString();const juce::String route=path=="direct"?"Direct peer":path=="mixed"?"Direct + relay":"Application relay";
        juce::String text="Offline Solo";if(connected){text=(r["authority"]==r["peer"]?"Hosting":"Connected")+juce::String(" / ")+route;if(static_cast<int>(r["compatiblePeers"])<static_cast<int>(r["peers"]))text="Checking client compatibility / "+route;}else if(phase=="connecting"||phase=="signaling")text="Connecting...";else if(phase=="reconnecting")text="Reconnecting...";else if(phase=="failed")text="Connection failed - return to Solo to retry";
        else if(phase=="preparing")text="Preparing room tracks...";
        if(connected&&r["legacyJogMode"]==juce::var(true))text+=" / Match VINYL on the older DJ build";
        connection.setText(text,juce::dontSendNotification);juce::StringArray names;if(auto* o=r["names"].getDynamicObject())for(const auto& entry:o->getProperties())names.add(entry.value.toString());people.setText(names.isEmpty()?(connected?"Waiting for another DJ":""):"Other DJs: "+names.joinIntoString(", "),juce::dontSendNotification);
    }
    void paint(juce::Graphics& g)override{g.fillAll(juce::Colour(0xff17191b));}
    void resized()override{
        auto a=getLocalBounds().reduced(18);title.setBounds(a.removeFromTop(28));a.removeFromTop(8);auto row=a.removeFromTop(30);nameLabel.setBounds(row.removeFromLeft(88));djName.setBounds(row.removeFromLeft(240));a.removeFromTop(8);row=a.removeFromTop(30);codeLabel.setBounds(row.removeFromLeft(88));roomCode.setBounds(row.removeFromLeft(240));
        a.removeFromTop(12);row=a.removeFromTop(34);host.setBounds(row.removeFromLeft(135));row.removeFromLeft(8);join.setBounds(row.removeFromLeft(135));row.removeFromLeft(8);leave.setBounds(row);
        a.removeFromTop(12);row=a.removeFromTop(34);copy.setBounds(row.removeFromRight(104));roomLabel.setBounds(row);connection.setBounds(a.removeFromTop(25));people.setBounds(a.removeFromTop(24));note.setBounds(a.removeFromTop(40));advanced.setBounds(a.removeFromTop(25));
        serviceLabel.setVisible(expanded);service.setVisible(expanded);if(expanded){a.removeFromTop(10);serviceLabel.setBounds(a.removeFromTop(22));service.setBounds(a.removeFromTop(30));}
    }
};
class RoomWindow final : public juce::DocumentWindow {
public:
    RoomPanel* panel=nullptr;
    RoomWindow():DocumentWindow("Syzygy room",juce::Colour(0xff17191b),DocumentWindow::closeButton){setUsingNativeTitleBar(true);panel=new RoomPanel;setContentOwned(panel,true);setResizable(false,false);panel->heightChanged=[this](int h){setContentComponentSize(470,h);};centreWithSize(470,385);}
    void closeButtonPressed()override{panel->end();setVisible(false);}
};
}
