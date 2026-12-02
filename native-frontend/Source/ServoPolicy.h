#pragma once
#include "SessionClock.h"
#include <optional>
namespace syzygy {
struct ServoState {
    bool playing=false,hasTrack=false,snapDeferredNoted=false;
    double anchorPos=0,anchorSession=0,rate=1,clockTrim=1,servoErr=0,bigErrSince=0,driftMs=0,servoAt=0;
    std::optional<double> placedAt;
    struct Seen{double pos,contextTime,trim;};std::optional<Seen> engineSeen;
};
struct ServoInput {
    double renderedPosition=0,renderedContextTime=0,renderedTrim=1;
    double sessionAtRender=0,sessionNow=0,localNow=0,lastClockStep=-std::numeric_limits<double>::infinity();
    double targetSpreadMs=0,jitterMs=0,pendingCorrectionMs=0;
    bool correlated=false,settled=false,stepPending=false,held=false;
};
enum class ServoAction{none,trim,snap,deferred};
ServoAction servo(ServoState& deck,const ServoInput& clock);

}
