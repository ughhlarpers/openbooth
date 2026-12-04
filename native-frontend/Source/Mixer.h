#pragma once
#include "BoothAppearance.h"
#include "EngineFileHost.h"
#include "../Engine/Crossfader.h"
#include <juce_gui_extra/juce_gui_extra.h>
namespace syzygy {
class MeterEnvelope {
    double level=0,last=0;
public:
    bool update(double peak){const auto now=juce::Time::getMillisecondCounterHiRes();const auto dt=last>0?(now-last)/1000:1;last=now;
        const auto next=juce::jlimit(0.0,2.0,std::max(std::isfinite(peak)?peak:0,level*std::exp(-dt*7)));
        if(std::abs(next-level)<=.0002)return false;
        level=next;return true;}
    void reset(){level=0;last=0;}
    float normalized() const noexcept {
        return static_cast<float>(juce::jlimit(0.0,1.0,(20*std::log10(std::max(level,.001))+60)/60));
    }
};
class LevelMeter final : public juce::Component {
    MeterEnvelope envelope;
public:
    void update(double peak){if(envelope.update(peak))repaint();}
    void reset(){envelope.reset();repaint();}
    void paint(juce::Graphics& g)override{
        const auto lane=getLocalBounds().toFloat().reduced(1);
        if(lane.isEmpty())return;
        g.setColour(themeColour(*this,ThemeRole::well));g.fillRoundedRectangle(lane,2);
        const bool horizontal=lane.getWidth()>lane.getHeight();
        const auto from=horizontal?lane.getTopLeft():lane.getBottomLeft();
        const auto to=horizontal?lane.getTopRight():lane.getTopLeft();
        juce::ColourGradient gradient(themeColour(*this,ThemeRole::meterLow),from,themeColour(*this,ThemeRole::clip),to,false);
        gradient.addColour(.80,themeColour(*this,ThemeRole::meterHigh));
        gradient.addColour(.91,themeColour(*this,ThemeRole::warning));
        g.setGradientFill(gradient);
        auto fill=lane;
        if(horizontal)fill.setWidth(fill.getWidth()*envelope.normalized());
        else fill.removeFromTop(fill.getHeight()*(1-envelope.normalized()));
        g.fillRoundedRectangle(fill,2);
    }
};
inline void applyKnobSignal(juce::Slider& knob,const MeterEnvelope& meter){
    const int percent=juce::roundToInt(meter.normalized()*100);
    auto& properties=knob.getProperties();
    if(properties["signalLevel"]==juce::var(percent))return;
    properties.set("signalLevel",percent);
    knob.repaint();
}
inline juce::Colour mixerChannelColour(size_t channel,const juce::Component* owner=nullptr) {
    const auto index=static_cast<size_t>(ThemeRole::deckA)+channel;
    return owner?themeColour(*owner,static_cast<ThemeRole>(index)):juce::Colour(themeSwatches[index].dark);
}
inline void rotary(juce::Slider& s,double neutral=.5){s.setSliderStyle(juce::Slider::RotaryVerticalDrag);s.setRange(0,1,.001);s.setValue(neutral,juce::dontSendNotification);
    s.setRotaryParameters(juce::MathConstants<float>::pi*1.25f,juce::MathConstants<float>::pi*2.75f,true);
    s.setTextBoxStyle(juce::Slider::NoTextBox,false,0,0);s.setDoubleClickReturnValue(true,neutral);}
class MixerChannel final : public juce::Component {
public:
    juce::Slider trim,hi,mid,low,filter,fader;
    juce::TextButton cue{"CUE"};
    LevelMeter meter;
    juce::Label name,levelLabel,trimLabel,hiLabel,midLabel,lowLabel,filterLabel;
    std::function<void(juce::String,double)> changed;
    std::function<void()> cueChanged;
    MixerChannel(){for(auto* c:std::initializer_list<juce::Component*>{&trim,&hi,&mid,&low,&filter,&fader,&cue,&meter,&name,&levelLabel,&trimLabel,&hiLabel,&midLabel,&lowLabel,&filterLabel})addAndMakeVisible(c);
        for(auto* s:{&trim,&hi,&mid,&low,&filter})rotary(*s);
        rotary(fader,1);fader.setTitle("Channel level");
        const auto bind=[this](juce::Slider& s,const char* key){s.onValueChange=[this,&s,key]{if(changed)changed(key,s.getValue());};};
        bind(trim,"trim");bind(hi,"eqHi");bind(mid,"eqMidHi");bind(low,"eqLo");bind(filter,"color");bind(fader,"fader");
        cue.setClickingTogglesState(true);cue.setColour(juce::TextButton::buttonOnColourId,juce::Colour(0xff318d8b));
        cue.onClick=[this]{if(cueChanged)cueChanged();};
        for(auto* l:{&name,&levelLabel,&trimLabel,&hiLabel,&midLabel,&lowLabel,&filterLabel}){l->setJustificationType(juce::Justification::centred);l->setFont(juce::FontOptions(11));}
        name.setFont(juce::FontOptions(12,juce::Font::bold));
        levelLabel.setText("LEVEL",juce::dontSendNotification);
        trimLabel.setText("TRIM",juce::dontSendNotification);hiLabel.setText("HI",juce::dontSendNotification);midLabel.setText("MID",juce::dontSendNotification);lowLabel.setText("LOW",juce::dontSendNotification);filterLabel.setText("COLOR",juce::dontSendNotification);
        trim.setTooltip("Input trim; double-click for unity");filter.setTooltip("Selected Sound Color FX amount; double-click for centre bypass");fader.setTooltip("Channel level; double-click for full level");
        hi.setTooltip("High EQ; double-click for neutral");mid.setTooltip("Mid EQ; double-click for neutral");low.setTooltip("Low EQ; double-click for neutral");}
    MeterEnvelope inputSignal;
    void identify(int index){const auto tint=mixerChannelColour(static_cast<size_t>(index),this);
        name.setText("CHANNEL "+juce::String(index+1)+" / "+juce::String::charToString(static_cast<juce::juce_wchar>('A'+index)),juce::dontSendNotification);
        for(auto* label:{&name,&hiLabel,&midLabel,&lowLabel,&trimLabel,&filterLabel,&levelLabel})
            label->setColour(juce::Label::textColourId,tint);
        for(auto* s:{&trim,&filter,&fader,&hi,&mid,&low})s->setColour(juce::Slider::rotarySliderFillColourId,tint);
        cue.setColour(juce::TextButton::buttonOnColourId,tint.interpolatedWith(themeColour(*this,ThemeRole::control),.62f));}
    void paint(juce::Graphics& g)override{
        g.fillAll(themeColour(*this,ThemeRole::panel));
        const auto controls=getLocalBounds().withHeight(filter.getBottom()+5).toFloat().reduced(1);
        g.setColour(themeColour(*this,ThemeRole::raised));g.fillRect(controls);
        const auto mark=controls.reduced(10.f,0.f).withHeight(1.f).translated(0,4.f);
        g.setColour(name.findColour(juce::Label::textColourId).withAlpha(.9f));
        g.fillRect(mark);
    }
    void resized()override{auto r=getLocalBounds().reduced(7);
        const int cueHeight=getHeight()<200?20:22;
        cue.setBounds(r.removeFromTop(cueHeight));
        name.setBounds(r.removeFromTop(17));
        const int beforeCue=r.getHeight();
        const int knobRow=juce::jlimit(26,64,beforeCue/4);
        auto level=r.removeFromTop(juce::jlimit(0,116,beforeCue-2*knobRow));
        auto meterArea=level.removeFromRight(10);
        level.removeFromRight(4);
        levelLabel.setBounds(level.removeFromBottom(14));
        const int diameter=juce::jmin(level.getWidth(),level.getHeight());
        fader.setBounds(level.withSizeKeepingCentre(diameter,diameter));
        meter.setBounds(meterArea.withY(fader.getY()).withHeight(diameter));
        const auto pair=[](juce::Rectangle<int> area,juce::Label& label,juce::Slider& slider){label.setBounds(area.removeFromTop(11));slider.setBounds(area);};
        auto eq=r.removeFromTop(knobRow);const auto third=eq.getWidth()/3;pair(eq.removeFromLeft(third),lowLabel,low);pair(eq.removeFromLeft(third),midLabel,mid);pair(eq,hiLabel,hi);
        auto tone=r.removeFromTop(knobRow);pair(tone.removeFromLeft(tone.getWidth()/2),trimLabel,trim);pair(tone,filterLabel,filter);
    }
};
class CrossfaderControls final : public juce::Component {
    juce::Label label;
public:
    juce::Slider position;
    juce::ComboBox curve;
    std::array<juce::ComboBox,4> routes;
    std::function<void(const juce::String&,double)> changed;

    CrossfaderControls() {
        addAndMakeVisible(position);
        position.setRange(0,1,.001);
        position.setValue(.5,juce::dontSendNotification);
        position.setDoubleClickReturnValue(true,.5);
        position.setSliderStyle(juce::Slider::LinearHorizontal);
        position.setTextBoxStyle(juce::Slider::NoTextBox,false,0,0);
        position.setTitle("Crossfader");
        position.setTooltip("Crossfader · double-click to centre");
        position.onValueChange=[this]{if(changed)changed("xf.pos",position.getValue());};
        addAndMakeVisible(label);
        label.setText("X-FADER",juce::dontSendNotification);
        label.setJustificationType(juce::Justification::centred);
        label.setFont(juce::FontOptions(10));
        addAndMakeVisible(curve);
        curve.addItemList({"Sharp","Medium","Smooth"},1);
        curve.setSelectedId(2,juce::dontSendNotification);
        curve.setTitle("Crossfader curve");
        curve.setTooltip("Crossfader curve");
        curve.onChange=[this]{if(changed)changed("xf.curve",curve.getSelectedId()-1);};
        for(std::size_t i=0;i<routes.size();++i){
            auto& route=routes[i];
            const auto deck=juce::String::charToString(static_cast<juce::juce_wchar>('A'+i));
            addAndMakeVisible(route);
            route.addItemList({deck+" Left",deck+" Thru",deck+" Right"},1);
            route.setSelectedId(2,juce::dontSendNotification);
            route.setTitle("Deck "+deck+" crossfader route");
            route.setTooltip("Deck "+deck+" · Left, Through or Right");
            route.onChange=[this,i]{if(changed)changed(routePath(i),routes[i].getSelectedId()-1);};
        }
    }
    static juce::String routePath(std::size_t i) {return "ch"+juce::String(static_cast<int>(i))+".xfassign";}
    void apply(const juce::String& path,double value) {
        if(path=="xf.pos")position.setValue(value,juce::dontSendNotification);
        else if(path=="xf.curve")curve.setSelectedId(1+static_cast<int>(value),juce::dontSendNotification);
        else routes[static_cast<std::size_t>(path[2]-'0')].setSelectedId(1+static_cast<int>(value),juce::dontSendNotification);
    }
    CrossfaderGains gains() const {
        CrossfaderGains out;
        for(std::size_t i=0;i<routes.size();++i)
            out[i]=crossfaderGain(position.getValue(),static_cast<CrossfaderRoute>(routes[i].getSelectedId()-1),
                                  static_cast<CrossfaderCurve>(curve.getSelectedId()-1));
        return out;
    }
    void resized() override {
        auto row=getLocalBounds().reduced(2,1);
        const int routeWidth=juce::jlimit(38,67,(row.getWidth()-124)/4);
        for(auto& route:routes)route.setBounds(row.removeFromLeft(routeWidth).reduced(1,0));
        label.setBounds(row.removeFromLeft(row.getWidth()>=166?53:0));
        curve.setBounds(row.removeFromRight(70).reduced(1,0));
        position.setBounds(row.reduced(5,0));
    }
};
inline juce::var mixerParam(juce::String node,juce::String name,double value){return object({{"t","param"},{"node",node},{"name",name},{"op","value"},{"value",value}});}
}
