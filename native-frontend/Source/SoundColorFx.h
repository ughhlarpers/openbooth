#pragma once
#include "Mixer.h"
#include "FxControls.h"
#include <map>
namespace syzygy {
class SoundColorFx final : public juce::Component {
public:
    inline static const juce::Identifier compactCaptionProperty{"compactColorFxCaption"};
    int selectedType=5;
    std::array<juce::TextButton,6> select;
    juce::Slider parameter;
    juce::Label title,paramLabel;
    std::function<void()> changed;
    SoundColorFx(){title.setText("COLOR FX",juce::dontSendNotification);paramLabel.setText("PARAM",juce::dontSendNotification);for(auto* l:{&title,&paramLabel}){l->setFont(juce::FontOptions(10));addAndMakeVisible(l);}rotary(parameter);parameter.setTooltip("Shared Sound Color FX parameter; double-click for neutral");addAndMakeVisible(parameter);parameter.onValueChange=[this]{if(changed)changed();};
        const char* labels[]{"SPACE","DUB ECHO","CRUSH","SWEEP","NOISE","FILTER"};for(size_t i=0;i<select.size();++i){auto& b=select[i];addAndMakeVisible(b);b.setButtonText(labels[i]);b.getProperties().set(compactCaptionProperty,true);b.setTooltip("Select "+juce::String(labels[i])+"; press again to turn Color FX off");b.onClick=[this,i]{choose(static_cast<int>(i));};}refresh();}
    void setAccent(juce::Colour colour){
        for(auto& button:select)button.setColour(juce::TextButton::buttonOnColourId,colour.darker(1.15f));
        for(auto* label:{&title,&paramLabel})label->setColour(juce::Label::textColourId,colour);
        parameter.setColour(juce::Slider::rotarySliderFillColourId,colour);
    }
    void refresh(){for(size_t i=0;i<select.size();++i)select[i].setToggleState(static_cast<int>(i)==selectedType,juce::dontSendNotification);}
    void choose(int type){if(type<0||type>5)return;selectedType=selectedType==type?-1:type;refresh();if(changed)changed();}
    std::map<juce::String,double> controlValues()const{return {{"scfx.type",selectedType},{"scfx.param",parameter.getValue()}};}
    bool applyControl(const juce::String& path,double value){if(!validColorValue(path,value))return false;if(path=="scfx.type")selectedType=static_cast<int>(value);else parameter.setValue(value,juce::dontSendNotification);refresh();return true;}
    void resized()override{
        auto row=getLocalBounds();
        const int parameterWidth=juce::jmin(row.getWidth(),row.getWidth()<464?28:32);
        const int labelWidth=juce::jmin(row.getWidth()-parameterWidth,row.getWidth()<464?28:37);
        const double scale=juce::jlimit(0.,1.,(row.getWidth()-parameterWidth-labelWidth)/395.);
        const auto take=[&](int width){return row.removeFromLeft(static_cast<int>(width*scale));};
        title.setBounds(take(65));
        for(size_t i=0;i<select.size();++i)select[i].setBounds(take(i==1?70:52).reduced(2));
        paramLabel.setBounds(row.removeFromLeft(labelWidth));
        paramLabel.setFont(juce::FontOptions(labelWidth<32?8.f:10.f));
        parameter.setBounds(row.removeFromLeft(parameterWidth));
    }
};
}
