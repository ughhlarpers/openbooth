#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <cmath>

namespace syzygy {
class TempoSlider final : public juce::Slider {
    static constexpr std::array<double,4> ranges{.06,.10,.16,1.};
    size_t rangeIndex=1;
    bool reset=false;
    double recalledRate=1;

    double span()const{return ranges[rangeIndex];}
    double constrain(double value)const{
        return juce::jlimit(juce::jmax(minimumRate,1.-span()),1.+span(),value);
    }
    void clearReset(){
        if(!reset)return;
        reset=false;
        repaint();
        if(controlsChanged)controlsChanged();
    }

public:
    // A zero transport rate is invalid. Wide retains the lowest nonzero
    // half-percent step and allows the full positive end of the fader.
    static constexpr double minimumRate=.005;
    std::function<double()> nominalBpm;
    std::function<void()> controlsChanged;

    bool resetActive()const{return reset;}
    juce::String rangeText()const{
        return rangeIndex==ranges.size()-1?"WIDE":
            juce::String::charToString(0xb1)+juce::String(juce::roundToInt(span()*100))+"%";
    }

    double valueToProportionOfLength(double value)override{
        if(reset&&value==1.)value=recalledRate;
        if(rangeIndex==ranges.size()-1&&value<=minimumRate)return 0.;
        return juce::jlimit(0.,1.,.5+(value-1.)/(2.*span()));
    }
    double proportionOfLengthToValue(double position)override{
        return constrain(1.+(position*2.-1.)*span());
    }
    double snapValue(double value,DragMode)override{
        clearReset();
        return constrain(value);
    }
    void moveToPosition(double position){
        clearReset();
        setValue(proportionOfLengthToValue(position),juce::sendNotificationSync);
    }
    void adjust(double change){
        clearReset();
        const auto current=getValue();
        // A tempo received from a peer or set by SYNC can lie outside this
        // client's fader range. Fine adjustments start from that exact rate.
        const auto next=std::abs(current-1.)>span()+1e-8?
            juce::jlimit(getMinimum(),getMaximum(),current+change):constrain(current+change);
        setValue(next,juce::sendNotificationSync);
    }
    void cycleRange(){
        const auto current=reset?recalledRate:getValue();
        const bool withinRange=current>=juce::jmax(minimumRate,1.-span())-1e-8&&current<=1.+span()+1e-8;
        const double position=valueToProportionOfLength(current);
        rangeIndex=(rangeIndex+1)%ranges.size();
        if(withinRange){
            const auto next=proportionOfLengthToValue(position);
            if(reset)recalledRate=next;
            else setValue(next,juce::sendNotificationSync);
        }
        repaint();
        if(controlsChanged)controlsChanged();
    }
    void toggleReset(){
        if(reset){
            clearReset();
            setValue(recalledRate,juce::sendNotificationSync);
        }else{
            recalledRate=getValue();
            reset=true;
            if(controlsChanged)controlsChanged();
            setValue(1,juce::sendNotificationSync);
        }
    }
    void displayNominal(double nominal){
        const auto value=std::abs(nominal);
        if(std::abs(value-1.)>1e-8)clearReset();
        setValue(value,juce::dontSendNotification);
    }
    void mouseDoubleClick(const juce::MouseEvent& event)override{
        clearReset();
        juce::Slider::mouseDoubleClick(event);
    }
    void mouseWheelMove(const juce::MouseEvent& event,const juce::MouseWheelDetails& wheel)override{
        if(wheel.deltaY==0)return;
        const auto bpm=nominalBpm?nominalBpm():120;
        const auto step=(event.mods.isShiftDown()?.01:.1)/std::max(20.0,bpm);
        adjust(wheel.deltaY>0?step:-step);
    }
};
}
