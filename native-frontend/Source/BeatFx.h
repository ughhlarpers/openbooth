#pragma once
#include "Mixer.h"
#include "FxControls.h"
#include "SoundColorFx.h"
#include <map>
namespace syzygy {
// UI/state only. The preserved Rust graph renders every effect.
class EffectChoice final : public juce::ComboBox {
    double encoderRemainder=0;
public:
    void resetEncoder(){encoderRemainder=0;}
    void setSelectedId(int id,juce::NotificationType notification=juce::sendNotificationAsync){
        resetEncoder();
        juce::ComboBox::setSelectedId(id,notification);
    }
    void stepEncoder(double delta){
        if(!std::isfinite(delta))return;
        const int current=getSelectedId();
        const double travel=juce::jlimit(1.-current,static_cast<double>(getNumItems()-current),encoderRemainder+delta);
        const auto steps=static_cast<int>(travel);
        const int next=current+steps;
        if(next!=current)setSelectedId(next,juce::sendNotificationSync);
        // A room can reject the requested selection while applying its snapshot.
        encoderRemainder=getSelectedId()==next?travel-steps:0.;
    }
    void step(float delta){if(delta!=0)setSelectedId(juce::jlimit(1,17,getSelectedId()+(delta>0?1:-1)),juce::sendNotificationSync);}
    void mouseWheelMove(const juce::MouseEvent&,const juce::MouseWheelDetails& wheel) override {step(wheel.deltaY);}
};
class BeatFx final : public juce::Component, private juce::Timer {
    double lastTap=0;
    std::vector<double> taps;
    bool flash=false;
    juce::Colour boothAccent{0xff7be0bd},targetAccent=boothAccent;
    void updateSwitchColour(){on.setColour(juce::TextButton::buttonOnColourId,targetAccent.darker(flash?.4f:1.7f));}
    void timerCallback()override {flash=!flash;updateSwitchColour();}
    void refreshAccent(){
        targetAccent=boothAccent;
        size_t selected=0,count=0;
        for(size_t i=0;i<4;++i)if(assign[i].getToggleState()){selected=i;++count;}
        if(count==1&&!assign[4].getToggleState())targetAccent=mixerChannelColour(selected,this);
        for(auto* knob:{&time,&depth})knob->setColour(juce::Slider::rotarySliderFillColourId,targetAccent);
        for(auto* label:{&title,&timeLabel,&depthLabel})label->setColour(juce::Label::textColourId,targetAccent);
        for(auto& band:frequency)band.setColour(juce::TextButton::buttonOnColourId,targetAccent.darker(1.7f));
        updateSwitchColour();
    }
public:
    SoundColorFx color;
    EffectChoice effect;
    juce::ComboBox beats,source;
    juce::TextButton on{"FX ON"},automatic{"AUTO"},tap{"TAP"},earlier{"-"},later{"+"};
    std::array<juce::TextButton,5> assign;
    std::array<juce::TextButton,3> frequency;
    juce::Slider time,depth,bpm;
    juce::Label timeLabel,depthLabel,title;
    std::function<void()> changed;
    double automaticBpm=120,manualBpm=120;
    static constexpr auto beatValues=fxBeatValues;
    BeatFx(){
        const char* names[]{"DELAY","ECHO","PING PONG","SPIRAL","HELIX","REVERB","SHIMMER","FLANGER","PHASER","FILTER","TRANS","ROLL","PITCH","VINYL BRAKE","TRIPLET FILTER","TRIPLET ROLL","MOBIUS"};
        int id=1;for(auto* name:names)effect.addItem(name,id++);effect.setSelectedId(2,juce::dontSendNotification);
        const char* fractions[]{"1/16 BEAT","1/8 BEAT","1/4 BEAT","1/2 BEAT","3/4 BEAT","1 BEAT","1 1/2 BEATS","2 BEATS","3 BEATS","4 BEATS","8 BEATS","16 BEATS"};
        id=1;for(auto* text:fractions)beats.addItem(text,id++);beats.setSelectedId(6,juce::dontSendNotification);
        for(int i=1;i<=4;++i)source.addItem("TEMPO "+juce::String::charToString(static_cast<juce::juce_wchar>('A'+i-1)),i);source.setSelectedId(1,juce::dontSendNotification);
        for(auto* c:std::initializer_list<juce::Component*>{&color,&effect,&beats,&source,&on,&automatic,&tap,&earlier,&later,&time,&depth,&bpm,&timeLabel,&depthLabel,&title})addAndMakeVisible(c);
        rotary(time);rotary(depth);bpm.setRange(20,400,.01);bpm.setValue(120,juce::dontSendNotification);bpm.setSliderStyle(juce::Slider::IncDecButtons);bpm.setTextBoxStyle(juce::Slider::TextBoxLeft,false,65,24);
        automatic.setClickingTogglesState(true);automatic.setToggleState(true,juce::dontSendNotification);on.setClickingTogglesState(true);
        const auto notify=[this]{if(changed)changed();};
        on.onClick=[this,notify]{refreshControls();notify();};
        automatic.onClick=[this,notify]{if(!automatic.getToggleState())bpm.setValue(manualBpm,juce::dontSendNotification);refreshControls();notify();};bpm.setEnabled(false);
        tap.onClick=[this,notify]{const auto now=juce::Time::getMillisecondCounterHiRes();const auto delta=now-lastTap;lastTap=now;
            if(delta<150||delta>3000){taps.clear();return;}taps.push_back(delta);if(taps.size()>7)taps.erase(taps.begin());
            auto sorted=taps;std::sort(sorted.begin(),sorted.end());automatic.setToggleState(false,juce::dontSendNotification);bpm.setEnabled(true);manualBpm=juce::jlimit(20.,400.,60000/sorted[sorted.size()/2]);bpm.setValue(manualBpm,juce::dontSendNotification);notify();};
        effect.onChange=[this,notify]{effect.resetEncoder();notify();};
        beats.onChange=source.onChange=notify;time.onValueChange=depth.onValueChange=notify;bpm.onValueChange=[this,notify]{if(!automatic.getToggleState())manualBpm=bpm.getValue();notify();};
        earlier.onClick=[this]{beats.setSelectedId(juce::jmax(1,beats.getSelectedId()-1),juce::sendNotificationSync);};
        later.onClick=[this]{beats.setSelectedId(juce::jmin(12,beats.getSelectedId()+1),juce::sendNotificationSync);};
        for(size_t i=0;i<assign.size();++i){auto& b=assign[i];addAndMakeVisible(b);b.setButtonText(i==4?"MASTER":juce::String::charToString(static_cast<juce::juce_wchar>('A'+i)));b.setClickingTogglesState(true);
            b.setToggleState(i==4,juce::dontSendNotification);b.onClick=[this,i,notify]{if(assign[i].getToggleState()){if(i==4){for(size_t k=0;k<4;++k)assign[k].setToggleState(false,juce::dontSendNotification);}else assign[4].setToggleState(false,juce::dontSendNotification);}refreshAccent();notify();};}
        for(size_t i=0;i<3;++i){auto& b=frequency[i];addAndMakeVisible(b);b.setButtonText(i==0?"HI":i==1?"MID":"LOW");b.setClickingTogglesState(true);b.setToggleState(true,juce::dontSendNotification);b.onClick=notify;}
        timeLabel.setText("TIME",juce::dontSendNotification);depthLabel.setText("DEPTH",juce::dontSendNotification);title.setText("BEAT FX",juce::dontSendNotification);
        effect.setTooltip("17 native effects; wheel up advances, wheel down returns");source.setTooltip("Deck supplying FX tempo and phase; independent of assignment");
        on.setTooltip("Immediate FX switch; beat-quantized switching is not bound yet");time.setTooltip("Effect time multiplier; double-click resets");depth.setTooltip("Effect depth; double-click resets");
    }
    void setAccent(juce::Colour colour){
        boothAccent=colour;
        for(size_t i=0;i<assign.size();++i){
            const auto tint=i<4?mixerChannelColour(i,this):colour;
            assign[i].setColour(juce::TextButton::buttonOnColourId,tint.darker(1.15f));
            assign[i].setColour(juce::TextButton::textColourOffId,tint);
        }
        for(auto* button:{&automatic,&tap})
            button->setColour(juce::TextButton::buttonOnColourId,colour.darker(1.35f));
        color.setAccent(colour);
        refreshAccent();
    }
    void refreshControls(){bpm.setEnabled(!automatic.getToggleState());if(on.getToggleState()){if(!isTimerRunning())startTimer(300);}else{stopTimer();flash=false;}refreshAccent();repaint();}
    std::map<juce::String,double> controlValues()const{
        int mask=0;for(size_t i=0;i<assign.size();++i)if(assign[i].getToggleState())mask|=1<<i;
        return {{"fx.select",effect.getSelectedId()-1},{"fx.beats",beatValues[static_cast<size_t>(beats.getSelectedId()-1)]},{"fx.depth",depth.getValue()},{"fx.time",time.getValue()},{"fx.on",on.getToggleState()?1.:0.},{"fx.freqHi",frequency[0].getToggleState()?1.:0.},{"fx.freqMid",frequency[1].getToggleState()?1.:0.},{"fx.freqLow",frequency[2].getToggleState()?1.:0.},{"fx.bpm",manualBpm},{"fx.automatic",automatic.getToggleState()?1.:0.},{"fx.source",source.getSelectedId()-1},{"fx.assign",mask}};
    }
    bool applyControl(const juce::String& path,double value){
        if(!validFxValue(path,value))return false;
        if(path=="fx.select")effect.setSelectedId(static_cast<int>(value)+1,juce::dontSendNotification);
        else if(path=="fx.beats")beats.setSelectedId(static_cast<int>(std::find(beatValues.begin(),beatValues.end(),value)-beatValues.begin())+1,juce::dontSendNotification);
        else if(path=="fx.source")source.setSelectedId(static_cast<int>(value)+1,juce::dontSendNotification);
        else if(path=="fx.depth")depth.setValue(value,juce::dontSendNotification);
        else if(path=="fx.time")time.setValue(value,juce::dontSendNotification);
        else if(path=="fx.on")on.setToggleState(value!=0,juce::dontSendNotification);
        else if(path=="fx.freqHi"||path=="fx.freqMid"||path=="fx.freqLow")frequency[path=="fx.freqHi"?0:path=="fx.freqMid"?1:2].setToggleState(value!=0,juce::dontSendNotification);
        else if(path=="fx.assign"){for(size_t i=0;i<assign.size();++i)assign[i].setToggleState((static_cast<int>(value)&(1<<i))!=0,juce::dontSendNotification);}
        else if(path=="fx.bpm")manualBpm=value;
        else if(path=="fx.automatic")automatic.setToggleState(value!=0,juce::dontSendNotification);
        bpm.setValue(automatic.getToggleState()?automaticBpm:manualBpm,juce::dontSendNotification);refreshControls();return true;
    }
    double effectiveBpm()const{return automatic.getToggleState()?automaticBpm:bpm.getValue();}
    void updateTempo(double value){automaticBpm=value;if(automatic.getToggleState())bpm.setValue(value,juce::dontSendNotification);}
    void paint(juce::Graphics& g)override{g.setColour(themeColour(*this,ThemeRole::raised));g.fillRoundedRectangle(getLocalBounds().toFloat(),5);}
    static int preferredHeight(int width,bool libraryShowing){return width<1000&&!libraryShowing?100:72;}
    void resized()override{
        const bool threeRows=getHeight()>=96;
        constexpr int rowHeight=28,knobWidth=168,tempoWidth=529,colorWidth=472;
        auto remaining=getLocalBounds().reduced(6);
        auto top=remaining.removeFromTop(rowHeight);
        auto bottom=remaining.removeFromTop(rowHeight);
        const auto fit=[](int available,int wanted){return juce::jlimit(0.,1.,static_cast<double>(available)/wanted);};
        const auto take=[](juce::Rectangle<int>& row,int width,double scale){
            return row.removeFromLeft(static_cast<int>(width*scale));
        };
        const int topKnobs=threeRows?0:juce::jmin(knobWidth,top.getWidth()*knobWidth/(740+knobWidth));
        auto knobs=top.removeFromRight(topKnobs);
        const double topScale=fit(top.getWidth(),740);
        title.setBounds(take(top,75,topScale));
        effect.setBounds(take(top,160,topScale).reduced(2));
        on.setBounds(take(top,65,topScale).reduced(2));
        for(auto& button:assign)button.setBounds(take(top,58,topScale).reduced(2));
        for(auto& button:frequency)button.setBounds(take(top,50,topScale).reduced(2));

        const int colorSpace=threeRows?0:juce::jmin(colorWidth,bottom.getWidth()*colorWidth/(tempoWidth+colorWidth));
        const double bottomScale=fit(bottom.getWidth()-colorSpace,tempoWidth+(threeRows?knobWidth:0));
        source.setBounds(take(bottom,120,bottomScale).reduced(2));
        automatic.setBounds(take(bottom,60,bottomScale).reduced(2));
        bpm.setBounds(take(bottom,105,bottomScale).reduced(2));
        tap.setBounds(take(bottom,55,bottomScale).reduced(2));
        earlier.setBounds(take(bottom,32,bottomScale).reduced(2));
        beats.setBounds(take(bottom,125,bottomScale).reduced(2));
        later.setBounds(take(bottom,32,bottomScale).reduced(2));

        if(threeRows)knobs=bottom;
        const auto knobScale=threeRows?bottomScale:fit(knobs.getWidth(),knobWidth);
        const int knobHeight=getWidth()>=1250?60:rowHeight;
        const float labelHeight=knobScale<.85?10.f:14.f;
        timeLabel.setFont(juce::FontOptions(labelHeight));
        depthLabel.setFont(juce::FontOptions(labelHeight));
        timeLabel.setBounds(take(knobs,42,knobScale));
        time.setBounds(take(knobs,38,knobScale).withHeight(knobHeight));
        depthLabel.setBounds(take(knobs,50,knobScale));
        depth.setBounds(take(knobs,38,knobScale).withHeight(knobHeight));
        color.setBounds((threeRows?remaining.removeFromTop(rowHeight):bottom).reduced(4,0));
    }
};
}
