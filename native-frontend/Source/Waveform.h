#pragma once
#include "BoothAppearance.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <array>
#include <vector>
#include <cmath>
#include <optional>

namespace syzygy {
// Same 150 Hz byte triplets, weighted time-window sampling, Float32 rounding,
// gain, minimum high-band height, seven colors and tie/layer rules as the
// production 0748/1711 painter. No producer-style replacement waveform.
inline std::array<float, 3> waveColumn(const std::vector<unsigned char>& data,
                                      double start, double end, float amplitude) {
    const auto count = static_cast<int>(data.size() / 3);
    const double left = start * 150.0, right = end * 150.0;
    const int first = std::max(0, static_cast<int>(std::floor(left)));
    const int last = std::min(count, std::max(static_cast<int>(std::floor(left)) + 1,
                                             static_cast<int>(std::ceil(right))));
    double low = 0, mid = 0, high = 0, weight = 0;
    for (int i = first; i < last; ++i) {
        const auto w = std::min(right, i + 1.0) - std::max(left, static_cast<double>(i));
        if (w <= 0) continue;
        low += data[static_cast<size_t>(i * 3)] * w;
        mid += data[static_cast<size_t>(i * 3 + 1)] * w;
        high += data[static_cast<size_t>(i * 3 + 2)] * w;
        weight += w;
    }
    const auto scale = .78 / 114.0 * amplitude;
    if (weight > 0) { low = low / weight * scale; mid = mid / weight * scale; high = high / weight * scale; }
    if (high < .5 && (low > 0 || mid > 0)) high = .5;
    return {static_cast<float>(low), static_cast<float>(mid), static_cast<float>(high)};
}
class Waveform final : public juce::Component, public juce::SettableTooltipClient {
    std::vector<unsigned char> bands;
    std::vector<unsigned char> rgb;
    bool preferImportedRgb=false;
public:
    size_t bandBytes()const{return bands.size();}
    size_t rgbBytes()const{return rgb.size();}
    size_t bandCapacityBytes()const{return bands.capacity();}
    size_t rgbCapacityBytes()const{return rgb.capacity();}
    std::vector<double> beatTimes;
    std::array<std::optional<double>,8> hotCues;
    std::array<juce::uint32,8> hotColors{0xffe7463d,0xfff28c32,0xffffd85a,0xfff2e9c8,0xff5db1d1,0xff3567ad,0xff65528d,0xff4e8b78};
    std::array<juce::String,8> suggestionLabels;
    std::array<std::optional<double>,8> suggestionTimes;
    double loopStart=0,loopEnd=0;
    bool loopActive=false;
    std::optional<double> loopInMark;
    bool gesturing=false,gestureFine=false;
    float gestureStartX=0;
    Waveform(){setWantsKeyboardFocus(true);setTooltip("Scroll to zoom. Drag to scratch or edit the grid; Shift-drag for fine movement.");}
    double duration = 0, position = 0, bpm = 0, firstBeat = 0;
    static constexpr auto dropHint = "Drop a track here or open Library";
    juce::String status = dropHint;
    // Invalidate through these methods when replacing analysis data. Overlays
    // remain live and are deliberately outside the cached waveform layer.
    bool rasterEnabled=true;
    // Optional moving-view policy: draw the changing window directly into the
    // target renderer instead of rebuilding a software raster every frame. The
    // single-deck layout enables this because its large waveform is latency
    // bound; the four-deck layout keeps the CPU-efficient raster.
    bool directWhileMoving=false;
    void setReducedMotionDetail(bool enabled){
        if(reducedMotionDetail==enabled)return;
        reducedMotionDetail=enabled;
        if(moving&&!overview)repaint();
    }
    void setMoving(bool active){
        if(moving==active)return;
        moving=active;
        if(reducedMotionDetail&&!overview)repaint();
    }
    void setWaveData(const std::vector<unsigned char>& b,const std::vector<unsigned char>& r,double seconds){
        // Drop an oversized allocation when loading a shorter waveform.
        if(b.size()<bands.capacity())
            std::vector<unsigned char>(b).swap(bands);
        else
            bands=b;
        if(r.size()<rgb.capacity())
            std::vector<unsigned char>(r).swap(rgb);
        else
            rgb=r;
        duration=seconds;
        waveRaster={};
        lastWindowValid=false;
        repaint();
    }
    void clearWaveData(){
        std::vector<unsigned char>().swap(bands);
        std::vector<unsigned char>().swap(rgb);
        waveRaster={};
        lastWindowValid=false;
        repaint();
    }
    uint64_t rasterBuildCount()const{return rasterBuilds;}
    size_t rasterBytes()const{return waveRaster.isNull()?0:static_cast<size_t>(waveRaster.getWidth())*waveRaster.getHeight()*4;}
    int overviewPlayheadColumn(double seconds) const {
        if ((bands.empty() && rgb.empty()) || duration <= 0 || getWidth() <= 0)
            return -1;
        return static_cast<int>(seconds / duration * getWidth());
    }
    juce::Rectangle<int> overviewPlayheadArea(int column) const {
        if (column < 0) return {};
        // Leave one logical pixel on either side for fractional display scales.
        return getLocalBounds().getIntersection({column - 1, 0, 3, getHeight()});
    }
    void setPosition(double seconds) {
        const int previous = overview ? overviewPlayheadColumn(position) : -1;
        position = seconds;
        if (!overview) {
            repaint();
            return;
        }
        const int next = overviewPlayheadColumn(position);
        if (previous == next) return;
        repaint(overviewPlayheadArea(previous));
        repaint(overviewPlayheadArea(next));
    }
    double visibleSeconds() const noexcept { return overview?duration:detailSpan; }
    void zoomBy(int step){
        if(overview||gesturing||step==0)return;
        const auto next=juce::jlimit(2.,32.,detailSpan*std::pow(2.,-.5*step));
        if(next==detailSpan)return;
        detailSpan=next;
        repaint();
    }
    std::function<void(double,double)> frameObserved;
    void refreshAppearance(bool prefersRgb=false){preferImportedRgb=prefersRgb;waveRaster={};repaint();}
    bool usesImportedRgb()const noexcept{return !rgb.empty()&&(preferImportedRgb||bands.empty());}
    void paint(juce::Graphics& g) override {
        struct PaintObservation {std::function<void(double,double)>& callback;double began;~PaintObservation(){if(callback)callback(began,juce::Time::getMillisecondCounterHiRes());}};
        PaintObservation observed{frameObserved,frameObserved?juce::Time::getMillisecondCounterHiRes():0.};
        g.fillAll(themeColour(*this,ThemeRole::waveform));
        const int width = getWidth();
        if ((bands.empty()&&rgb.empty()) || duration <= 0 || width <= 0) {
            if ((!overview && status.isNotEmpty()) || showOverviewHint) {
                g.setColour(themeColour(*this,ThemeRole::muted));
                g.drawFittedText(overview ? juce::String(dropHint) : status, getLocalBounds().reduced(4, 0), juce::Justification::centred, 1);
            }
            return;
        }
        const double span = visibleSeconds();
        const double start = overview ? 0 : position - span * .4;
        paintWaveLayer(g,span,start,width);
        if(loopActive){g.setColour(themeColour(*this,ThemeRole::loop).withAlpha(.19f));const auto left=static_cast<float>((loopStart-start)/span*width),right=static_cast<float>((loopEnd-start)/span*width);
            g.fillRect(left,0.f,right-left,static_cast<float>(getHeight()));}
        if(loopInMark){const auto x=static_cast<int>((*loopInMark-start)/span*width);g.setColour(themeColour(*this,ThemeRole::loop));g.drawVerticalLine(x,0,static_cast<float>(getHeight()));}
        if (!overview && bpm >= 20 && bpm <= 400) {
            const auto beat = 60.0 / bpm;
            if(!beatTimes.empty()){
                for(auto it=std::lower_bound(beatTimes.begin(),beatTimes.end(),start);it!=beatTimes.end()&&*it<start+span;++it){g.setColour(themeColour(*this,(it-beatTimes.begin())%4==0?ThemeRole::downbeat:ThemeRole::beat).withAlpha((it-beatTimes.begin())%4==0?.60f:.33f));g.drawVerticalLine(static_cast<int>((*it-start)/span*width),0,static_cast<float>(getHeight()));}
            }else for (int n = static_cast<int>(std::ceil((start - firstBeat) / beat)); firstBeat + n * beat < start + span; ++n) {
                const auto x = static_cast<float>((firstBeat + n * beat - start) / span * width);
                g.setColour(themeColour(*this,n%4==0?ThemeRole::downbeat:ThemeRole::beat).withAlpha(n%4==0?.60f:.33f));
                g.drawVerticalLine(static_cast<int>(x), 0, static_cast<float>(getHeight()));
            }
        }
        for(size_t i=0;i<hotCues.size();++i){
            const auto point=hotCues[i]?hotCues[i]:suggestionTimes[i];
            if(!point||*point<start||*point>=start+span)continue;
            const auto x=static_cast<int>((*point-start)/span*width);
            const auto cue=juce::Colour(hotColors[i]);
            auto label=juce::String::charToString(static_cast<juce::juce_wchar>('A'+i));
            const bool suggestion=suggestionLabels[i].isNotEmpty();
            if(suggestion)label+=" "+suggestionLabels[i];
            const int markerWidth=suggestion?std::max(16,std::min(94,getWidth()-x)):16;
            g.setColour(cue);
            if(suggestion){
                g.drawRect(x,0,markerWidth,14);
                g.drawVerticalLine(x,14.f,static_cast<float>(getHeight()));
            }else{
                g.fillRect(x,0,markerWidth,14);
                g.setColour(cue.contrasting());
                g.drawText(label,x,0,16,14,juce::Justification::centred);
            }
            if(suggestion)g.drawFittedText(label,x+1,0,markerWidth-2,14,juce::Justification::centred,1);
        }
        g.setColour(themeColour(*this,ThemeRole::playhead));
        const int playhead = overview ? overviewPlayheadColumn(position)
                                      : static_cast<int>((position - start) / span * width);
        g.drawVerticalLine(playhead, 0, static_cast<float>(getHeight()));
    }
    std::function<bool()> onGestureStart;
    std::function<void(double)> onGestureChange;
    std::function<void()> onGestureEnd;
    void beginAt(float x,bool fine=false){if(overview||duration<=0)return;gestureFine=fine;gestureStartX=x;gesturing=onGestureStart&&onGestureStart();}
    void dragTo(float x){if(gesturing&&getWidth()>0&&onGestureChange)onGestureChange((x-gestureStartX)*visibleSeconds()/getWidth()*(gestureFine?.1:1));}
    void endGesture(){if(!gesturing)return;gesturing=false;if(onGestureEnd)onGestureEnd();}
    void mouseDown(const juce::MouseEvent& e) override {if(overview)seek(e);else beginAt(e.position.x,e.mods.isShiftDown());}
    void mouseDrag(const juce::MouseEvent& e) override {if(overview)seek(e);else dragTo(e.position.x);}
    void mouseUp(const juce::MouseEvent&)override{endGesture();}
    std::function<void(int)> onOverviewZoom;
    void mouseWheelMove(const juce::MouseEvent&,const juce::MouseWheelDetails& details)override{
        if(details.deltaY==0||details.isInertial)return;
        const int step=details.deltaY>0?1:-1;
        if(overview&&onOverviewZoom)onOverviewZoom(step);
        else zoomBy(step);
    }
    void focusLost(FocusChangeType)override{endGesture();}
    bool keyPressed(const juce::KeyPress& key)override{if(key==juce::KeyPress::escapeKey&&gesturing){endGesture();return true;}return false;}
    bool overview = false, showOverviewHint = false;
    std::function<void(double)> onSeek;
private:
    bool reducedMotionDetail=false,moving=false;
    double detailSpan=8.;
    juce::Image waveRaster;
    float rasterScale=0;double rasterStart=0,rasterSpan=0;uint64_t rasterBuilds=0;
    int rasterStride=1;
    // The last window actually painted, used to detect a stationary view. A
    // moving view is drawn directly into the target renderer: rebuilding a
    // software raster every frame costs far more than the same geometry on the
    // Direct2D window. A stationary view builds/reuses the raster so overlay
    // and beatgrid edits stay cheap.
    bool lastWindowValid=false;double lastStart=0,lastSpan=0;float lastScale=0;int lastWidth=0,lastHeight=0;
    void rememberWindow(double span,double start,float scale,int width,int height){
        lastWindowValid=true;lastStart=start;lastSpan=span;lastScale=scale;lastWidth=width;lastHeight=height;
    }
    bool sameAsLast(double span,double start,float scale,int width,int height)const{
        return lastWindowValid&&lastStart==start&&lastSpan==span&&lastScale==scale
            &&lastWidth==width&&lastHeight==height;
    }
    void paintWaveLayer(juce::Graphics& g,double span,double start,int width){
        // Only the scrolling waveform is simplified. Beat markers, cues and
        // the playhead are composited at display resolution in paint().
        const bool reduced=reducedMotionDetail&&moving&&!overview;
        const int stride=reduced?2:1;
        const auto scale=std::max(1.f,g.getInternalContext().getPhysicalPixelScaleFactor())*(reduced?.5f:1.f);
        if(!rasterEnabled){
            drawWaveLayer(g,span,start,width,stride);
            rememberWindow(span,start,scale,width,getHeight());
            return;
        }
        const auto w=static_cast<int>(std::ceil(width*scale)),h=static_cast<int>(std::ceil(getHeight()*scale));
        // A view owns at most one 16 MiB raster; extreme geometry keeps the
        // existing path painter instead of allocating an unbounded image.
        if(w<=0||h<=0||static_cast<int64_t>(w)*h>4*1024*1024){
            // Do not keep the previous size's image alive when the view grows
            // past the bounded-raster limit.
            waveRaster={};rasterScale=0;rasterStart=0;rasterSpan=0;
            drawWaveLayer(g,span,start,width,stride);
            rememberWindow(span,start,scale,width,getHeight());
            return;
        }
        const bool cached=!waveRaster.isNull()&&waveRaster.getWidth()==w&&waveRaster.getHeight()==h
            &&rasterScale==scale&&rasterStart==start&&rasterSpan==span&&rasterStride==stride;
        if(!cached){
            // Only build after a second paint at the same window. That is the
            // stationary case (paused deck, grid/loop/cue edit); a moving view
            // with directWhileMoving never reaches it and draws directly.
            if(directWhileMoving&&!sameAsLast(span,start,scale,width,getHeight())){
                drawWaveLayer(g,span,start,width,stride);
                rememberWindow(span,start,scale,width,getHeight());
                return;
            }
            const bool resized=waveRaster.isNull()||waveRaster.getWidth()!=w||waveRaster.getHeight()!=h||rasterScale!=scale;
            if(resized)waveRaster=juce::Image(juce::Image::RGB,w,h,false,juce::SoftwareImageType());
            juce::Graphics layer(waveRaster);layer.fillAll(themeColour(*this,ThemeRole::waveform));layer.addTransform(juce::AffineTransform::scale(scale));drawWaveLayer(layer,span,start,width,stride);
            rasterScale=scale;rasterStart=start;rasterSpan=span;rasterStride=stride;++rasterBuilds;
        }
        rememberWindow(span,start,scale,width,getHeight());
        juce::Graphics::ScopedSaveState saved(g);g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);g.drawImageTransformed(waveRaster,juce::AffineTransform::scale(1.f/scale));
    }
    void drawWaveLayer(juce::Graphics& g,double span,double start,int width,int stride){
        const float amplitude = getHeight() * .47f;
        std::array<juce::Path, 7> paths;
        if(usesImportedRgb()){
            const auto tintId=themeColourId(ThemeRole::importedWaveTint);
            const auto& look=getLookAndFeel();
            const auto tint=look.isColourSpecified(tintId)?look.findColour(tintId):juce::Colours::transparentBlack;
            for(int x=0;x<width;x+=stride){const int next=std::min(width,x+stride);const auto left=(start+x*span/width)*150,right=(start+next*span/width)*150;
                int height=0,color=0;
                for(int i=std::max(0,static_cast<int>(std::floor(left)));i<std::min(static_cast<int>(rgb.size()/2),static_cast<int>(std::ceil(right)));++i){
                    const int word=rgb[static_cast<size_t>(i*2)]*256+rgb[static_cast<size_t>(i*2+1)],h=(word>>2)&31;
                    if(h>height){height=h;color=((word>>13)<<6)|(((word>>10)&7)<<3)|((word>>7)&7);}}
                if(height>0){const auto h=std::max(1.f,height/31.f*amplitude);g.setColour(tint.isTransparent()?juce::Colour::fromRGB(static_cast<juce::uint8>((color>>6)*36),static_cast<juce::uint8>(((color>>3)&7)*36),static_cast<juce::uint8>(std::min(255,40+(color&7)*32))):tint);
                    g.fillRect(static_cast<float>(x),getHeight()*.5f-h,static_cast<float>(next-x),h*2);}
            }
        }else{
        for (int x = 0; x < width; x+=stride) {
            const int next=std::min(width,x+stride);
            const auto h = waveColumn(bands, start + x * span / width, start + next * span / width, amplitude);
            const auto low = h[0], mid = h[1], high = h[2];
            const auto largest = std::max({low, mid, high}), smallest = std::min({low, mid, high});
            const auto middle = low + mid + high - largest - smallest;
            auto add = [&](int layer, float height) { if (height > 0) paths[static_cast<size_t>(layer)].addRectangle(
                static_cast<float>(x), getHeight() * .5f - height, static_cast<float>(next-x), height * 2); };
            add(low >= mid && low >= high ? 0 : mid > low && mid >= high ? 1 : 2, largest);
            if (high <= low && high <= mid) add(3, middle);
            else if (mid < high && mid < low) add(4, middle);
            else if (low < high && low < mid) add(5, middle);
            add(6, smallest);
        }
        for(size_t i=0;i<paths.size();++i){
            const auto role=static_cast<ThemeRole>(static_cast<size_t>(ThemeRole::waveLow)+i);
            g.setColour(themeColour(*this,role));g.fillPath(paths[i]);
        }
        }
    }
    void seek(const juce::MouseEvent& e) {
        if (duration <= 0 || getWidth()<=0) return;
        const double span = visibleSeconds(), start = overview ? 0 : position - span * .4;
        if (onSeek) onSeek(juce::jlimit(0.0, duration, start + e.position.x / getWidth() * span));
    }
};
}
