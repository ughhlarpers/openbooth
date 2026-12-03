#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
namespace syzygy {
class MappingOverlay final : public juce::Component {
public:
    struct Entry {juce::Component* control;juce::String target;};
    std::vector<Entry> entries;
    std::vector<juce::Component*> navigation;
    std::function<void(juce::String)> chosen;
    std::function<void()> cancelled;
    int hovered=-1;
    MappingOverlay(){setWantsKeyboardFocus(true);setMouseCursor(juce::MouseCursor::PointingHandCursor);}
    juce::Rectangle<int> area(const Entry& e)const{return getLocalArea(e.control,e.control->getLocalBounds());}
    bool hitTest(int x,int y)override{
        for(const auto* control:navigation)
            if(control->isShowing()&&getLocalArea(control,control->getLocalBounds()).contains(x,y))return false;
        return true;
    }
    void hoverAt(juce::Point<int> p){const int old=hovered;hovered=-1;for(size_t i=0;i<entries.size();++i)if(entries[i].control->isShowing()&&area(entries[i]).contains(p)){hovered=static_cast<int>(i);break;}
        if(old!=hovered){if(old>=0)repaint(area(entries[static_cast<size_t>(old)]).expanded(4));if(hovered>=0)repaint(area(entries[static_cast<size_t>(hovered)]).expanded(4));}}
    void selectAt(juce::Point<int> p){hoverAt(p);if(hovered>=0&&chosen)chosen(entries[static_cast<size_t>(hovered)].target);}
    void mouseMove(const juce::MouseEvent& e)override{hoverAt(e.getPosition());}
    void mouseExit(const juce::MouseEvent&)override{hovered=-1;repaint();}
    void mouseDown(const juce::MouseEvent& e)override{selectAt(e.getPosition());}
    bool keyPressed(const juce::KeyPress& key)override{if(key==juce::KeyPress::escapeKey){if(cancelled)cancelled();return true;}return false;}
    void paint(juce::Graphics& g)override{for(size_t i=0;i<entries.size();++i){const auto& e=entries[i];if(!e.control->isShowing())continue;const auto r=area(e).toFloat().reduced(.5f);const bool hot=static_cast<int>(i)==hovered;
            g.setColour(juce::Colour(hot?0xffffd36b:0xff59d5d0).withAlpha(hot?.16f:.035f));g.fillRoundedRectangle(r,4);g.setColour(juce::Colour(hot?0xffffd36b:0xff59d5d0).withAlpha(hot?1.f:.55f));g.drawRoundedRectangle(r,4,hot?2.5f:1.f);}
        auto r=getLocalBounds().removeFromBottom(28).reduced(8,2);g.setColour(juce::Colour(0xf0101113));g.fillRoundedRectangle(r.toFloat(),4);g.setColour(juce::Colours::white);g.drawFittedText("MIDI LEARN / Open FX or change deck controls. Pick a highlight, then move your controller. Esc cancels.",r.reduced(8,0),juce::Justification::centredLeft,1);}
};
}
