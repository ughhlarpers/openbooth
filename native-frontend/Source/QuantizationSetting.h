#pragma once
#include "SyncPolicy.h"
#include <cmath>
namespace syzygy {
// One shared value preserves both the division and its disabled state.
// 1..6 are enabled; 7..12 retain the same divisions while disabled.
struct QuantizationSetting {
    int division=4;
    bool enabled=false;
    static bool valid(double value){return std::isfinite(value)&&value>=1&&value<=12&&std::floor(value)==value;}
    static QuantizationSetting decode(int value){return value>=1&&value<=12?QuantizationSetting{(value-1)%6+1,value<=6}:QuantizationSetting{};}
    int encode()const{return division+(enabled?0:6);}
    LaunchQuantization mode()const{return enabled?static_cast<LaunchQuantization>(division):LaunchQuantization::off;}
    LaunchQuantization jumpMode()const{return enabled?static_cast<LaunchQuantization>(division<4?division:4):LaunchQuantization::off;}
    double beats()const{return division==1?.125:division==2?.25:division==3?.5:division==4?1.:division==5?4.:16.;}
};
}
