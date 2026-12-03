#pragma once
#include "SharedHandoff.h"

namespace syzygy {
class HandoffPanel final : public juce::Component {
public:
    using Combo=juce::ComboBox;
    using Button=juce::TextButton;
    Combo outgoing,incoming,editor,section,kind,entry;
    juce::TextEditor start,end,custom;
    juce::ToggleButton trusted{"4/4 grid confirmed"};
    Button useStart{"Start at playhead"},useEnd{"End at playhead"},save{"Save section"},fresh{"New section"},remove{"Delete"};
    Button prepare{"Prepare cue"},ready{"Ready"},arm{"Arm Play"},cancel{"Cancel"};
    juce::Label reference,incomingStatus,status,editHeading,actionHeading;

    HandoffPanel() {
        const juce::StringArray decks{"Deck A","Deck B","Deck C","Deck D"};
        for(auto* box:{&outgoing,&incoming,&editor})box->addItemList(decks,1);
        outgoing.setSelectedId(1);incoming.setSelectedId(2);editor.setSelectedId(1);
        outgoing.setTitle("Outgoing deck");
        incoming.setTitle("Incoming deck");
        editor.setTitle("Deck to edit");
        section.setTextWhenNothingSelected("New section");
        entry.setTextWhenNothingSelected("Choose entry cue");
        kind.addItemList(sectionKinds,1);kind.setSelectedId(1);
        custom.setInputRestrictions(48);
        custom.setTextToShowWhenEmpty("Custom label",juce::Colours::grey);
        start.setInputRestrictions(16,"0123456789.");
        end.setInputRestrictions(16,"0123456789.");
        start.setTextToShowWhenEmpty("Start (s)",juce::Colours::grey);
        end.setTextToShowWhenEmpty("End (s)",juce::Colours::grey);
        ready.setClickingTogglesState(true);
        ready.setColour(Button::buttonOnColourId,juce::Colour(0xff275d58));
        arm.setColour(Button::buttonColourId,juce::Colour(0xff385768));
        editHeading.setText("Edit sections",juce::dontSendNotification);
        actionHeading.setText("Prepare the transition",juce::dontSendNotification);
        for(auto* heading:{&editHeading,&actionHeading})heading->setFont(juce::FontOptions(17,juce::Font::bold));
        for(auto* c:std::initializer_list<juce::Component*>{&outgoing,&incoming,&editor,&section,&kind,&entry,
            &start,&end,&custom,&trusted,&useStart,&useEnd,&save,&fresh,&remove,&prepare,&ready,&arm,&cancel,
            &reference,&incomingStatus,&status,&editHeading,&actionHeading})addAndMakeVisible(c);
        setSize(680,420);
    }
    void paint(juce::Graphics& g)override{g.fillAll(juce::Colour(0xff15191e));}
    void resized()override{
        auto area=getLocalBounds().reduced(16);
        const auto row=[&](int height=31){auto r=area.removeFromTop(height);area.removeFromTop(7);return r;};
        actionHeading.setBounds(row(24));
        auto select=row();
        outgoing.setBounds(select.removeFromLeft(select.getWidth()/2).reduced(3,0));
        incoming.setBounds(select.reduced(3,0));
        reference.setBounds(row(25));
        incomingStatus.setBounds(row(25));
        auto actions=row(34);
        entry.setBounds(actions.removeFromLeft(actions.getWidth()-390).reduced(3,0));
        prepare.setBounds(actions.removeFromLeft(109).reduced(3,0));
        ready.setBounds(actions.removeFromLeft(78).reduced(3,0));
        arm.setBounds(actions.removeFromLeft(109).reduced(3,0));
        cancel.setBounds(actions.reduced(3,0));
        editHeading.setBounds(row(24));
        auto choose=row();
        editor.setBounds(choose.removeFromLeft(98).reduced(3,0));
        section.setBounds(choose.removeFromLeft(184).reduced(3,0));
        kind.setBounds(choose.removeFromLeft(106).reduced(3,0));
        custom.setBounds(choose.reduced(3,0));
        auto time=row();
        start.setBounds(time.removeFromLeft(88).reduced(3,0));
        useStart.setBounds(time.removeFromLeft(138).reduced(3,0));
        end.setBounds(time.removeFromLeft(88).reduced(3,0));
        useEnd.setBounds(time.removeFromLeft(138).reduced(3,0));
        trusted.setBounds(time.reduced(3,0));
        auto edit=row();
        fresh.setBounds(edit.removeFromLeft(117).reduced(3,0));
        save.setBounds(edit.removeFromLeft(120).reduced(3,0));
        remove.setBounds(edit.removeFromLeft(91).reduced(3,0));
        status.setBounds(row(26));
    }
};
class HandoffWindow final : public juce::DocumentWindow {
public:
    HandoffPanel* panel;
    std::function<void()> closing;
    HandoffWindow():juce::DocumentWindow("Syzygy · Shared Handoff",juce::Colour(0xff15191e),closeButton),
        panel(new HandoffPanel){
        setUsingNativeTitleBar(true);
        setContentOwned(panel,true);
        centreWithSize(680,420);
    }
    void closeButtonPressed()override{if(closing)closing();setVisible(false);}
};
}
