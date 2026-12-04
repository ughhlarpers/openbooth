#pragma once
#include "BendGrainRenderer.h"
#include "ScratchSampleRenderer.h"
#include "SteadyStretchRenderer.h"

namespace syzygy::experimental {
struct LoopSampleWindow {
    bool enabled=false;
    double start=0,end=0,nominalRate=1;
    double wrap(double position) const noexcept {
        if(enabled && std::isfinite(start) && std::isfinite(end) && end>start){
            const double length=end-start;
            if(position>=end)return start+std::fmod(position-start,length);
            if(position<start&&nominalRate<0)return end-std::fmod(start-position,length);
        }
        return position;
    }
};

// Direct, bend and classic steady sample paths with one splice history. The
// host supplies resolved native motion and path choice; clocks, scheduling,
// transport and the separate studio processor are not replaced here.
class DeckSampleRenderer {
public:
    struct Input {
        double beforeStep=0,position=0,velocity=1,keyRatio=1,effectiveRate=1;
        bool bend=false,steady=false,scratchHeld=false,discontinuous=false;
        LoopSampleWindow loop;
        bool repeatPausedFrame=false;
    };
    struct Frame {float left=0,right=0;};
    bool reset(StereoGrainSearch::Query source,std::span<const double> weights,bool corrections) noexcept {
        ready=false;query=source;bendWindow=weights;correct=corrections;path=0;bendLive=false;
        previousL=previousR=offsetL=offsetR=0;
        if(!bendRenderer.reset(source,0,bendWindow)||!directRenderer.reset(source.left,source.right,source.trackRate,source.outputRate,corrections)||!steadyRenderer.reset(source))return false;
        repeatLength=static_cast<int>(std::round(.1736*source.outputRate));
        repeatCursor=-1;decay=std::exp(-1/(.0015*source.outputRate));ready=true;return true;
    }
    Frame process(const Input& input) noexcept {
        if(!ready||!std::isfinite(input.beforeStep)||!std::isfinite(input.position)
            ||!std::isfinite(input.velocity)||!std::isfinite(input.keyRatio)||input.keyRatio<=0||input.keyRatio>4
            ||!std::isfinite(input.effectiveRate)||std::abs(input.effectiveRate)>64||(input.bend&&input.steady))return {};
        if(input.repeatPausedFrame){
            // A paused CDJ deck auditions a fixed window ending at its anchor.
            // Restart reads fresh sampler history and never splices this window.
            if(path!=0 && !reset(query,bendWindow,correct))return {};
            if(input.discontinuous || repeatCursor<0 || repeatCursor>=repeatLength){
                repeatStart=input.loop.wrap(input.position)-input.effectiveRate*repeatLength/query.outputRate;
                repeatCursor=0;
            }
            const double position=(repeatStart+input.effectiveRate*repeatCursor/query.outputRate)*query.trackRate;
            ++repeatCursor;
            const auto right=query.right.empty()?query.left:query.right;
            return {static_cast<float>(cubicTrackSample(query.left,position)),
                    static_cast<float>(cubicTrackSample(right,position))};
        }
        const int nextPath=input.steady?1:input.bend?2:3;
        bool arm=input.discontinuous||(path!=0&&path!=nextPath);
        path=nextPath;
        double left=0,right=0;
        if(input.steady){
            bendLive=false;
            const auto value=steadyRenderer.process(input.position,input.loop.wrap(input.position),input.effectiveRate,input.keyRatio);
            left=value.left;right=value.right;arm|=value.discontinuity;
        }else if(input.bend){
            if(!bendLive){
                const auto correlation=correct?BendGrainRenderer::Correlation::stereo:BendGrainRenderer::Correlation::leftOnlyReference;
                if(!bendRenderer.reset(query,input.loop.wrap(input.beforeStep),bendWindow,correlation))return {};
                bendLive=true;
            }
            const auto value=bendRenderer.processPrecise(input.loop.wrap(input.position),input.keyRatio);
            left=value.left;right=value.right;
        }else{
            bendLive=false;
            const auto value=directRenderer.processPrecise(input.loop.wrap(input.position),input.velocity,input.scratchHeld);
            left=value.left;right=value.right;
        }
        if(arm){offsetL=previousL-left;offsetR=previousR-right;}
        if(offsetL!=0||offsetR!=0){
            left+=offsetL;right+=offsetR;offsetL*=decay;offsetR*=decay;
            if(std::abs(offsetL)<1e-6)offsetL=0;
            if(std::abs(offsetR)<1e-6)offsetR=0;
        }
        previousL=left;previousR=right;
        return {static_cast<float>(left),static_cast<float>(right)};
    }
private:
    StereoGrainSearch::Query query;
    std::span<const double> bendWindow;
    BendGrainRenderer bendRenderer;
    ScratchSampleRenderer directRenderer;
    // Preserve this read head while another path is active, just as the native
    // routine does. A short jog must not force an invented steady reset.
    SteadyStretchRenderer steadyRenderer;
    double decay=0,previousL=0,previousR=0,offsetL=0,offsetR=0;
    double repeatStart=0;
    int path=0,repeatLength=0,repeatCursor=-1;
    bool ready=false,correct=true,bendLive=false;
};
}
