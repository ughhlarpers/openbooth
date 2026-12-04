#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
namespace syzygy {
class MappingOverlay final : public juce::Component {
public:
    struct Entry {juce::Component* control;juce::String target,label;};
    std::vector<Entry> entries;
    std::vector<juce::Component*> navigation;
    std::function<void(juce::String)> chosen;
    std::function<void()> cancelled;
    juce::Rectangle<int> instructionBounds;
    int hovered=-1;
    MappingOverlay(){setWantsKeyboardFocus(true);setMouseCursor(juce::MouseCursor::PointingHandCursor);}
    juce::Rectangle<int> area(const Entry& e)const{return getLocalArea(e.control,e.control->getLocalBounds());}
    static juce::Font captionFont(){return juce::Font(juce::FontOptions(12.f));}
    juce::String instruction()const{
        return instructionBounds.getWidth()<260?"Pick one | Esc cancels":"Pick a highlighted control. Esc cancels.";
    }
    juce::Rectangle<int> labelBounds(const Entry& entry)const{
        constexpr int height=22,gap=6;
        const auto screen=getLocalBounds().reduced(4);
        if(screen.isEmpty())return {};
        const auto anchor=area(entry);
        const int width=juce::jmin(screen.getWidth(),juce::GlyphArrangement::getStringWidthInt(captionFont(),entry.label)+16);
        const int x=juce::jlimit(screen.getX(),screen.getRight()-width,anchor.getX());
        const int y=anchor.getBottom()+gap+height<=screen.getBottom()?anchor.getBottom()+gap:anchor.getY()-gap-height;
        return {x,juce::jlimit(screen.getY(),juce::jmax(screen.getY(),screen.getBottom()-height),y),width,height};
    }
    bool hitTest(int x,int y)override{
        for(const auto* control:navigation)
            if(control->isShowing()&&getLocalArea(control,control->getLocalBounds()).contains(x,y))return false;
        return true;
    }
    void hoverAt(juce::Point<int> p){const int old=hovered;hovered=-1;for(size_t i=0;i<entries.size();++i)if(entries[i].control->isShowing()&&area(entries[i]).contains(p)){hovered=static_cast<int>(i);break;}
        if(old!=hovered){repaintEntry(old);repaintEntry(hovered);}}
    void repaintEntry(int index){
        if(index<0)return;
        const auto& e=entries[static_cast<size_t>(index)];
        repaint(area(e).expanded(4).getUnion(labelBounds(e)));
    }
    void selectAt(juce::Point<int> p){hoverAt(p);if(hovered>=0&&chosen)chosen(entries[static_cast<size_t>(hovered)].target);}
    void mouseMove(const juce::MouseEvent& e)override{hoverAt(e.getPosition());}
    void mouseExit(const juce::MouseEvent&)override{hovered=-1;repaint();}
    void mouseDown(const juce::MouseEvent& e)override{selectAt(e.getPosition());}
    bool keyPressed(const juce::KeyPress& key)override{if(key==juce::KeyPress::escapeKey){if(cancelled)cancelled();return true;}return false;}
    void paint(juce::Graphics& g)override{for(size_t i=0;i<entries.size();++i){const auto& e=entries[i];if(!e.control->isShowing())continue;const auto r=area(e).toFloat().reduced(.5f);const bool hot=static_cast<int>(i)==hovered;
            g.setColour(juce::Colour(hot?0xffffd36b:0xff59d5d0).withAlpha(hot?.16f:.035f));g.fillRoundedRectangle(r,4);g.setColour(juce::Colour(hot?0xffffd36b:0xff59d5d0).withAlpha(hot?1.f:.55f));g.drawRoundedRectangle(r,4,hot?2.5f:1.f);}
        auto r=instructionBounds.reduced(0,2);
        g.setColour(juce::Colour(0xff101113));g.fillRoundedRectangle(r.toFloat(),4);
        g.setColour(juce::Colours::white);g.setFont(captionFont());
        g.drawFittedText(instruction(),r.reduced(8,0),juce::Justification::centredLeft,1);
        if(hovered>=0){
            const auto& e=entries[static_cast<size_t>(hovered)];
            if(e.control->isShowing()&&e.label.isNotEmpty()){
                const auto badge=labelBounds(e);
                g.setColour(juce::Colour(0xff101113));g.fillRoundedRectangle(badge.toFloat(),4);
                g.setColour(juce::Colour(0xffffd36b));g.drawRoundedRectangle(badge.toFloat().reduced(.5f),4,1);
                g.drawFittedText(e.label,badge.reduced(8,0),juce::Justification::centredLeft,1);
            }
        }
    }
};
}
