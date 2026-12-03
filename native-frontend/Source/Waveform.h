#pragma once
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
public:
    size_t bandBytes()const{return bands.size();}
    size_t rgbBytes()const{return rgb.size();}
    size_t bandCapacityBytes()const{return bands.capacity();}
    size_t rgbCapacityBytes()const{return rgb.capacity();}
    std::vector<double> beatTimes;
    std::array<std::optional<double>,8> hotCues;
    std::array<juce::uint32,8> hotColors{0xffe7463d,0xfff28c32,0xffffd85a,0xfff2e9c8,0xff5db1d1,0xff3567ad,0xff65528d,0xff4e8b78};
    double loopStart=0,loopEnd=0;
    bool loopActive=false;
    std::optional<double> loopInMark;
    bool gesturing=false,gestureFine=false;
    float gestureStartX=0;
    Waveform(){setWantsKeyboardFocus(true);setTooltip("Drag to scratch; Shift-drag for fine movement. Overview seeks. GRID mode drags the beatgrid.");}
    double duration = 0, position = 0, bpm = 0, firstBeat = 0;
    struct Section {double startSample=0,endSample=0;juce::String label;};
    std::vector<Section> sections;
    double sectionSampleRate=48000;
    bool sectionsEnabled=true;
    void setSections(std::vector<Section> value,double sampleRate=48000){
        sections=std::move(value);
        sectionSampleRate=sampleRate>0?sampleRate:48000;
        repaint();
    }
    void setSectionsEnabled(bool enabled){if(sectionsEnabled==enabled)return;sectionsEnabled=enabled;repaint();}
    size_t sectionBytes()const{return sections.capacity()*sizeof(Section);}
    static constexpr auto dropHint = "Drop audio here or open FILE or USB";
    juce::String status = dropHint;
    // Invalidate through these methods when replacing analysis data. Overlays
    // remain live and are deliberately outside the cached waveform layer.
    bool rasterEnabled=true;
    // Optional moving-view policy: draw the changing window directly into the
    // target renderer instead of rebuilding a software raster every frame. The
    // single-deck layout enables this because its large waveform is latency
    // bound; the four-deck layout keeps the CPU-efficient raster.
    bool directWhileMoving=false;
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
    std::function<void(double,double)> frameObserved;
    void paint(juce::Graphics& g) override {
        struct PaintObservation {std::function<void(double,double)>& callback;double began;~PaintObservation(){if(callback)callback(began,juce::Time::getMillisecondCounterHiRes());}};
        PaintObservation observed{frameObserved,frameObserved?juce::Time::getMillisecondCounterHiRes():0.};
        g.fillAll(juce::Colour(0xff080a0c));
        const int width = getWidth();
        if ((bands.empty()&&rgb.empty()) || duration <= 0 || width <= 0) {
            if (!overview && status.isNotEmpty()) {
                g.setColour(juce::Colour(0xff92989e));
                g.drawFittedText(status, getLocalBounds().reduced(4, 0), juce::Justification::centred, 1);
            }
            return;
        }
        const double span = overview ? duration : 8.0;
        const double start = overview ? 0 : position - span * .4;
        paintWaveLayer(g,span,start,width);
        if(sectionsEnabled&&sectionSampleRate>0){
            // Same time-to-pixel mapping as the loop, cue, beatgrid and playhead overlays,
            // applied directly to the section's sample range.
            const auto sampleToPixel=[&](double sample){return static_cast<float>((sample/sectionSampleRate-start)/span*width);};
            for(const auto& section:sections){
                const auto left=juce::jmax(0.f,sampleToPixel(section.startSample));
                const auto right=juce::jmin(static_cast<float>(width),sampleToPixel(section.endSample));
                if(right<=left)continue;
                g.setColour(juce::Colour(0x3035a3ff));
                g.fillRect(left,0.f,right-left,static_cast<float>(getHeight()));
                g.setColour(juce::Colour(0x8035a3ff));
                g.drawVerticalLine(static_cast<int>(left),0,static_cast<float>(getHeight()));
                g.drawVerticalLine(static_cast<int>(right),0,static_cast<float>(getHeight()));
                if(right-left>=24.f){
                    g.setColour(juce::Colours::white.withAlpha(.8f));
                    g.setFont(10.f);
                    g.drawFittedText(section.label,static_cast<int>(left)+2,1,static_cast<int>(right-left)-4,12,juce::Justification::centredLeft,1);
                }
            }
        }
        if(loopActive){g.setColour(juce::Colour(0x30ff8b28));const auto left=static_cast<float>((loopStart-start)/span*width),right=static_cast<float>((loopEnd-start)/span*width);
            g.fillRect(left,0.f,right-left,static_cast<float>(getHeight()));}
        if(loopInMark){const auto x=static_cast<int>((*loopInMark-start)/span*width);g.setColour(juce::Colour(0xffffa300));g.drawVerticalLine(x,0,static_cast<float>(getHeight()));}
        if (!overview && bpm >= 20 && bpm <= 400) {
            const auto beat = 60.0 / bpm;
            if(!beatTimes.empty()){
                for(auto it=std::lower_bound(beatTimes.begin(),beatTimes.end(),start);it!=beatTimes.end()&&*it<start+span;++it){g.setColour(juce::Colour((it-beatTimes.begin())%4==0?0x99ed4b43:0x557c828b));g.drawVerticalLine(static_cast<int>((*it-start)/span*width),0,static_cast<float>(getHeight()));}
            }else for (int n = static_cast<int>(std::ceil((start - firstBeat) / beat)); firstBeat + n * beat < start + span; ++n) {
                const auto x = static_cast<float>((firstBeat + n * beat - start) / span * width);
                g.setColour(juce::Colour(n % 4 == 0 ? 0x99ed4b43 : 0x557c828b));
                g.drawVerticalLine(static_cast<int>(x), 0, static_cast<float>(getHeight()));
            }
        }
        for(size_t i=0;i<hotCues.size();++i)if(hotCues[i]&&*hotCues[i]>=start&&*hotCues[i]<start+span){const auto x=static_cast<int>((*hotCues[i]-start)/span*width);g.setColour(juce::Colour(hotColors[i]));g.fillRect(x,0,16,14);g.setColour(juce::Colours::white);g.drawText(juce::String::charToString(static_cast<juce::juce_wchar>('A'+i)),x,0,16,14,juce::Justification::centred);}
        g.setColour(juce::Colours::white);
        g.drawVerticalLine(static_cast<int>((position - start) / span * width), 0, static_cast<float>(getHeight()));
    }
    std::function<bool()> onGestureStart;
    std::function<void(double)> onGestureChange;
    std::function<void()> onGestureEnd;
    void beginAt(float x,bool fine=false){if(overview||duration<=0)return;gestureFine=fine;gestureStartX=x;gesturing=onGestureStart&&onGestureStart();}
    void dragTo(float x){if(gesturing&&getWidth()>0&&onGestureChange)onGestureChange((x-gestureStartX)*8.0/getWidth()*(gestureFine?.1:1));}
    void endGesture(){if(!gesturing)return;gesturing=false;if(onGestureEnd)onGestureEnd();}
    void mouseDown(const juce::MouseEvent& e) override {if(overview)seek(e);else beginAt(e.position.x,e.mods.isShiftDown());}
    void mouseDrag(const juce::MouseEvent& e) override {if(overview)seek(e);else dragTo(e.position.x);}
    void mouseUp(const juce::MouseEvent&)override{endGesture();}
    void focusLost(FocusChangeType)override{endGesture();}
    bool keyPressed(const juce::KeyPress& key)override{if(key==juce::KeyPress::escapeKey&&gesturing){endGesture();return true;}return false;}
    bool overview = false;
    std::function<void(double)> onSeek;
private:
    juce::Image waveRaster;
    float rasterScale=0;double rasterStart=0,rasterSpan=0;uint64_t rasterBuilds=0;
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
        const auto scale=std::max(1.f,g.getInternalContext().getPhysicalPixelScaleFactor());
        if(!rasterEnabled){
            drawWaveLayer(g,span,start,width);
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
            drawWaveLayer(g,span,start,width);
            rememberWindow(span,start,scale,width,getHeight());
            return;
        }
        const bool cached=!waveRaster.isNull()&&waveRaster.getWidth()==w&&waveRaster.getHeight()==h
            &&rasterScale==scale&&rasterStart==start&&rasterSpan==span;
        if(!cached){
            // Only build after a second paint at the same window. That is the
            // stationary case (paused deck, grid/loop/cue edit); a moving view
            // with directWhileMoving never reaches it and draws directly.
            if(directWhileMoving&&!sameAsLast(span,start,scale,width,getHeight())){
                drawWaveLayer(g,span,start,width);
                rememberWindow(span,start,scale,width,getHeight());
                return;
            }
            const bool resized=waveRaster.isNull()||waveRaster.getWidth()!=w||waveRaster.getHeight()!=h||rasterScale!=scale;
            if(resized)waveRaster=juce::Image(juce::Image::RGB,w,h,false,juce::SoftwareImageType());
            juce::Graphics layer(waveRaster);layer.fillAll(juce::Colour(0xff080a0c));layer.addTransform(juce::AffineTransform::scale(scale));drawWaveLayer(layer,span,start,width);
            rasterScale=scale;rasterStart=start;rasterSpan=span;++rasterBuilds;
        }
        rememberWindow(span,start,scale,width,getHeight());
        juce::Graphics::ScopedSaveState saved(g);g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);g.drawImageTransformed(waveRaster,juce::AffineTransform::scale(1.f/scale));
    }
    void drawWaveLayer(juce::Graphics& g,double span,double start,int width){
        const float amplitude = getHeight() * .47f;
        std::array<juce::Path, 7> paths;
        if(bands.empty()){
            for(int x=0;x<width;++x){const auto left=(start+x*span/width)*150,right=(start+(x+1)*span/width)*150;
                int height=0,color=0;
                for(int i=std::max(0,static_cast<int>(std::floor(left)));i<std::min(static_cast<int>(rgb.size()/2),static_cast<int>(std::ceil(right)));++i){
                    const int word=rgb[static_cast<size_t>(i*2)]*256+rgb[static_cast<size_t>(i*2+1)],h=(word>>2)&31;
                    if(h>height){height=h;color=((word>>13)<<6)|(((word>>10)&7)<<3)|((word>>7)&7);}}
                if(height>0){const auto h=std::max(1.f,height/31.f*amplitude);g.setColour(juce::Colour::fromRGB(static_cast<juce::uint8>((color>>6)*36),static_cast<juce::uint8>(((color>>3)&7)*36),static_cast<juce::uint8>(std::min(255,40+(color&7)*32))));
                    g.fillRect(static_cast<float>(x),getHeight()*.5f-h,1.f,h*2);}
            }
        }else{
        for (int x = 0; x < width; ++x) {
            const auto h = waveColumn(bands, start + x * span / width, start + (x + 1) * span / width, amplitude);
            const auto low = h[0], mid = h[1], high = h[2];
            const auto largest = std::max({low, mid, high}), smallest = std::min({low, mid, high});
            const auto middle = low + mid + high - largest - smallest;
            auto add = [&](int layer, float height) { if (height > 0) paths[static_cast<size_t>(layer)].addRectangle(
                static_cast<float>(x), getHeight() * .5f - height, 1.0f, height * 2); };
            add(low >= mid && low >= high ? 0 : mid > low && mid >= high ? 1 : 2, largest);
            if (high <= low && high <= mid) add(3, middle);
            else if (mid < high && mid < low) add(4, middle);
            else if (low < high && low < mid) add(5, middle);
            add(6, smallest);
        }
        constexpr std::array<juce::uint32, 7> colors{0xff004ee0, 0xffffa300, 0xffffffff,
            0xffb16200, 0xffbbccf5, 0xfffff0d5, 0xfff4ead5};
        for (size_t i = 0; i < paths.size(); ++i) { g.setColour(juce::Colour(colors[i])); g.fillPath(paths[i]); }
        }
    }
    void seek(const juce::MouseEvent& e) {
        if (duration <= 0) return;
        const double span = overview ? duration : 8.0, start = overview ? 0 : position - span * .4;
        if (onSeek) onSeek(juce::jlimit(0.0, duration, start + e.position.x / getWidth() * span));
    }
};
}
