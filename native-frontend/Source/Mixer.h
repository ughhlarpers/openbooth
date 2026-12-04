#pragma once
#include "EngineFileHost.h"
#include "../Engine/Crossfader.h"
#include <juce_gui_extra/juce_gui_extra.h>
namespace syzygy {
class LevelMeter final : public juce::Component {
    double level=0,last=0;
public:
    void update(double peak){const auto now=juce::Time::getMillisecondCounterHiRes();const auto dt=last>0?(now-last)/1000:1;last=now;
        const auto next=juce::jlimit(0.0,2.0,std::max(std::isfinite(peak)?peak:0,level*std::exp(-dt*7)));
        if(std::abs(next-level)>.0002){level=next;repaint();}}
    void paint(juce::Graphics& g)override{const auto r=getLocalBounds().toFloat();g.setColour(juce::Colour(0xff080a0c));g.fillRoundedRectangle(r,2);
        const auto amount=static_cast<float>(juce::jlimit(0.0,1.0,(20*std::log10(std::max(level,.001))+60)/60));
        auto lane=r.reduced(1);
        const bool horizontal=lane.getWidth()>lane.getHeight();
        const float length=horizontal?lane.getWidth():lane.getHeight();
        const int count=juce::jlimit(1,20,static_cast<int>(length/4));
        const float step=length/static_cast<float>(count);
        for(int i=0;i<count;++i){
            const auto mark=horizontal?juce::Rectangle<float>{lane.getX()+i*step,lane.getY(),step-1,lane.getHeight()}
                :juce::Rectangle<float>{lane.getX(),lane.getBottom()-(i+1)*step,lane.getWidth(),step-1};
            const float threshold=static_cast<float>(i+1)/count;
            g.setColour(threshold>amount?juce::Colour(0xff26292a):threshold>.94f?juce::Colour(0xfffa6256)
                         :threshold>.80f?juce::Colour(0xffecc35d):juce::Colour(0xff54cf91));
            g.fillRect(mark);
        }}
};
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
        rotary(fader,.7);fader.setDoubleClickReturnValue(true,1);fader.setTitle("Channel level");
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
    void identify(int index){const juce::Colour colors[]{juce::Colour(0xffe95049),juce::Colour(0xffe6c94c),juce::Colour(0xff58b6d2),juce::Colour(0xffa788cf)};
        name.setText("CHANNEL "+juce::String(index+1)+" / "+juce::String::charToString(static_cast<juce::juce_wchar>('A'+index)),juce::dontSendNotification);
        name.setColour(juce::Label::textColourId,colors[index]);for(auto* s:{&trim,&hi,&mid,&low,&filter,&fader})s->setColour(juce::Slider::rotarySliderFillColourId,colors[index]);}
    void paint(juce::Graphics& g)override{
        g.fillAll(juce::Colour(0xff141516));
        const auto controls=getLocalBounds().withHeight(cue.getBottom()+5).toFloat().reduced(1);
        g.setColour(juce::Colour(0xff1d1e1f));g.fillRoundedRectangle(controls,5);
        g.setColour(juce::Colour(0xff313233));g.drawRoundedRectangle(controls,5,1);
        const auto mark=controls.reduced(10.f,0.f).withHeight(1.f).translated(0,4.f);
        g.setColour(name.findColour(juce::Label::textColourId).withAlpha(.9f));
        g.fillRect(mark);
    }
    void resized()override{auto r=getLocalBounds().reduced(7);name.setBounds(r.removeFromTop(17));
        const int cueHeight=getHeight()<200?20:22;
        const int beforeCue=r.getHeight()-cueHeight;
        const int knobRow=juce::jlimit(26,64,beforeCue/4);
        auto level=r.removeFromTop(juce::jlimit(0,116,beforeCue-2*knobRow));
        auto meterArea=level.removeFromRight(10);
        level.removeFromRight(4);
        levelLabel.setBounds(level.removeFromBottom(14));
        const int diameter=juce::jmin(level.getWidth(),level.getHeight());
        fader.setBounds(level.withSizeKeepingCentre(diameter,diameter));
        meter.setBounds(meterArea.withY(fader.getY()).withHeight(diameter));
        const auto pair=[](juce::Rectangle<int> area,juce::Label& label,juce::Slider& slider){label.setBounds(area.removeFromTop(11));slider.setBounds(area);};
        auto eq=r.removeFromTop(knobRow);const auto third=eq.getWidth()/3;pair(eq.removeFromLeft(third),hiLabel,hi);pair(eq.removeFromLeft(third),midLabel,mid);pair(eq,lowLabel,low);
        auto tone=r.removeFromTop(knobRow);pair(tone.removeFromLeft(tone.getWidth()/2),trimLabel,trim);pair(tone,filterLabel,filter);
        cue.setBounds(r.removeFromTop(cueHeight));}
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
        for(auto& route:routes)route.setBounds(row.removeFromLeft(67).reduced(1,0));
        label.setBounds(row.removeFromLeft(53));
        curve.setBounds(row.removeFromRight(70).reduced(1,0));
        position.setBounds(row.reduced(5,0));
    }
};
inline juce::var mixerParam(juce::String node,juce::String name,double value){return object({{"t","param"},{"node",node},{"name",name},{"op","value"},{"value",value}});}
}
