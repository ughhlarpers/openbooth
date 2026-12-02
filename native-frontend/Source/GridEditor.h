#pragma once
#include <optional>
#include "EngineFileHost.h"
#include "MusicalGrid.h"
#include <juce_gui_extra/juce_gui_extra.h>

namespace syzygy {
class GridEditor final : public juce::Component {
public:
    Grid value, original;
    std::vector<Grid> history;
    juce::Label label;
    juce::TextEditor bpm;
    juce::TextButton earlier{"- GRID"},later{"+ GRID"},beatOne{"BEAT 1 HERE"},half{"/2"},twice{"x2"},undo{"UNDO"},reset{"RESET"},constant{"CONSTANT"};
    std::function<double()> position;
    std::function<void()> changed;
    bool updating=false;
    GridEditor() {
        for(auto* c:std::initializer_list<juce::Component*>{&label,&bpm,&earlier,&later,&beatOne,&half,&twice,&undo,&reset,&constant})addAndMakeVisible(c);
        label.setText("GRID BPM",juce::dontSendNotification);bpm.setInputRestrictions(8,"0123456789.");
        bpm.onTextChange=[this]{if(updating)return;const auto n=bpm.getText().getDoubleValue();if(n>=20&&n<=400&&!value.variable){remember();value.bpm=n;notify(false);}};
        earlier.setTooltip("Move grid earlier 1 ms; hold Shift for 0.1 ms");later.setTooltip("Move grid later 1 ms; hold Shift for 0.1 ms");
        earlier.setRepeatSpeed(350,70);later.setRepeatSpeed(350,70);
        earlier.onClick=[this]{shift(-1);};later.onClick=[this]{shift(1);};
        beatOne.onClick=[this]{remember();const auto delta=(position?position():0)-value.origin;value.origin+=delta;for(auto& b:value.beats)b+=delta;notify();};
        half.onClick=[this]{scale(.5);};twice.onClick=[this]{scale(2);};
        constant.onClick=[this]{remember();value.variable=false;value.beats.clear();notify();};
        undo.onClick=[this]{if(history.empty())return;value=history.back();history.pop_back();notify();};
        reset.onClick=[this]{remember();value=original;notify();};
        setGrid({});
    }
    void setGrid(Grid g){original=value=std::move(g);history.clear();notify();}
    void remember(){history.push_back(value);if(history.size()>64)history.erase(history.begin());}
    void shift(int direction,std::optional<bool> fine={}){remember();const auto delta=direction*(fine.value_or(juce::ModifierKeys::getCurrentModifiersRealtime().isShiftDown())?.0001:.001);
        value.origin+=delta;for(auto& b:value.beats)b+=delta;notify();}
    void scale(double factor){if(value.variable || value.bpm*factor<20 || value.bpm*factor>400)return;remember();value.bpm*=factor;notify();}
    void notify(bool updateText=true){updating=true;if(updateText)bpm.setText(value.bpm>0?juce::String(value.bpm,4):"",false);updating=false;
        bpm.setEnabled(!value.variable);half.setEnabled(!value.variable);twice.setEnabled(!value.variable);constant.setVisible(value.variable);undo.setEnabled(!history.empty());if(changed)changed();}
    void resized()override{auto r=getLocalBounds();auto row=r.removeFromTop(26);label.setBounds(row.removeFromLeft(65));bpm.setBounds(row.removeFromLeft(72).reduced(2));
        half.setBounds(row.removeFromLeft(32).reduced(1));twice.setBounds(row.removeFromLeft(32).reduced(1));beatOne.setBounds(row.removeFromLeft(100).reduced(1));
        auto bottom=r.removeFromTop(26);const int buttonWidth=juce::jmin(70,bottom.getWidth()/5);
        for(auto* b:{&earlier,&later,&undo,&reset,&constant})b->setBounds(bottom.removeFromLeft(buttonWidth).reduced(1));}
};
}
