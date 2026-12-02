#pragma once
#include "SyncPolicy.h"
#include <cmath>
namespace syzygy {
// Keep the policy's musical line when its nearest aligned start is before the
// file boundary. The decoder begins at zero when that same line reaches zero.
// A scheduled start must not use native immediate/launch queue compensation.
inline std::vector<SyncPlacement> nativeSyncStart(std::vector<SyncPlacement> plan){
    if(plan.size()==1){auto& p=plan.front();if(p.playing&&p.launch&&std::isfinite(p.position)&&p.position<0&&std::isfinite(p.rate)&&p.rate>0){p.at-=p.position/p.rate*1000;p.position=0;p.launch=false;}}
    return plan;
}
}
