#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
#include "DiagnosticsStats.h"
#include "ProcessSampler.h"
namespace syzygy {
class PerformancePanel final : public juce::Component, private juce::Timer {
    juce::Label title,summary,note;
    juce::TextEditor detail;
    juce::TextButton copy{"Have a bug? Copy report"};
    juce::TextButton* deckPreview;
    double lastTick=0,nextRefresh=0;
    RecentNumbers intervals;
    uint64_t stalls=0;
    void timerCallback()override{
        const auto now=juce::Time::getMillisecondCounterHiRes();
        if(lastTick>0){const auto delta=now-lastTick;intervals.add(delta);if(delta>50)++stalls;}lastTick=now;
        if(observe)observe(now);
        if(now>=nextRefresh){nextRefresh=now+1000;refresh();}
    }
    static juce::String number(const juce::var& v,int decimals=1){return v.isVoid()?juce::String("unavailable"):juce::String(static_cast<double>(v),decimals);}
public:
    juce::ToggleButton reducedWaveforms{"Reduce moving waveform detail"};
    ProcessSampler processes;
    std::function<juce::var()> state;
    std::function<void(double)> observe;
    std::function<void(bool)> activeChanged;
    explicit PerformancePanel(juce::TextButton* preview):deckPreview(preview){
        for(auto* c:std::initializer_list<juce::Component*>{&title,&summary,&note,&copy,&detail,&reducedWaveforms})addAndMakeVisible(c);
        if(deckPreview)addAndMakeVisible(*deckPreview);
        title.setText("Performance",juce::dontSendNotification);title.setFont(juce::Font(juce::FontOptions(20.f)));
        summary.setJustificationType(juce::Justification::topLeft);summary.setFont(juce::Font(juce::FontOptions(15.f)));
        detail.setMultiLine(true);detail.setReadOnly(true);detail.setScrollbarsShown(true);detail.setFont(juce::Font(juce::FontOptions(12.f)));
        note.setText("Resources sampled while open. Engine reports count since audio start. Paints are not presented FPS.",juce::dontSendNotification);
        reducedWaveforms.setTooltip("Use fewer display pixels while a deck waveform scrolls. Paused waveforms, overviews and beat markers keep their full detail.");
        copy.onClick=[this]{const auto text=juce::JSON::toString(report(),false);detail.setText(text,false);juce::SystemClipboard::copyTextToClipboard(text);
            note.setText(juce::SystemClipboard::getTextFromClipboard()==text?"Copied. Send this report to a developer.":"Clipboard busy. Select and copy the report below.",juce::dontSendNotification);};
        setSize(700,620);
    }
    ~PerformancePanel()override{end();}
    void begin(){if(isTimerRunning())return;intervals.clear();stalls=0;lastTick=nextRefresh=0;if(activeChanged)activeChanged(true);processes.setActive(true);startTimer(16);refresh();}
    void end(){stopTimer();processes.setActive(false);if(activeChanged)activeChanged(false);}
    bool polling()const{return isTimerRunning();}
    juce::var report(){auto r=state?state():object({});r.getDynamicObject()->setProperty("processes",processes.report());r.getDynamicObject()->setProperty("ui",object({{"callbackIntervalMs",intervals.report()},{"gapsOver50Ms",static_cast<juce::int64>(stalls)},{"method","16 ms message-thread callback while panel is open; not a JavaScript long-task or GPU counter"}}));return r;}
    void refresh(){
        const auto r=report(),p=r["processes"],a=r["audio"],n=r["network"];juce::String text;
        text<<"CPU: "<<number(p["cpuPercentHostCapacity"])<<"% of host capacity    Private committed RAM: ";
        text<<(p["privateCommittedBytes"].isVoid()?juce::String("unavailable"):juce::String(static_cast<double>(p["privateCommittedBytes"])/1048576.,1)+" MiB");
        text<<"\nUI callback p95: "<<number(r["ui"]["callbackIntervalMs"]["p95"])<<" ms    Gaps over 50 ms: "<<juce::String(static_cast<juce::int64>(stalls));
        auto connection=n["transport"].toString();
        if(n["phase"].toString()=="offline")connection="Offline Solo";
        else if(n["phase"].toString()=="joined"&&static_cast<int>(n["peers"])==0)connection="Waiting for another DJ";
        text<<"\nConnection: "<<connection;
        text<<"\nNetwork RTT p50: "<<number(n["roundTripMs"]["p50"])<<" ms    Clock jitter: "<<number(n["clockJitterMs"])<<" ms";
        text<<"\nFresh control lateness p95: "<<number(n["freshControlLatenessMs"]["p95"])<<" ms";
        const auto backend=a["backend"].toString();
        text<<"\n"<<(backend.isNotEmpty()?backend:juce::String("Audio"))<<" buffer: "<<number(a["bufferDurationMs"])<<" ms";
        const auto deviceLatency=a["deviceReportedLatencyMs"];
        if(!deviceLatency.isVoid())text<<"    Output latency (driver): "<<number(deviceLatency)<<" ms";
        if(!a["queueDurationMs"].isVoid())text<<"    Queued audio: "<<number(a["queueDurationMs"])<<" ms";
        const auto health=a["engineHealth"];text<<"\nEngine reports: "<<health["starvationEvents"].toString()<<" starved / "<<health["lostTimeEvents"].toString()<<" lost time / "<<health["stretchSteps"].toString()<<" stretch adjustments";
        const auto gpu=p["gpuUtilizationPercent"];
        text<<"\nGPU (app engine): "<<number(gpu)<<(gpu.isVoid()?"":"%")<<"    End-to-end audio latency: unavailable\n";
        if(auto* rows=r["waveforms"]["decks"].getArray())for(int i=0;i<rows->size();++i){const auto& row=rows->getReference(i);text<<"Deck "<<juce::String(i+1)<<": "<<(static_cast<bool>(row["moving"])?number(row["paintsPerSecond"])+" paints/s":"idle")<<"    ";}
        summary.setText(text,juce::dontSendNotification);if(!detail.hasKeyboardFocus(true))detail.setText(juce::JSON::toString(r,false),false);
    }
    void paint(juce::Graphics& g)override{g.fillAll(juce::Colour(0xff17191b));}
    void resized()override{auto a=getLocalBounds().reduced(18);title.setBounds(a.removeFromTop(30));a.removeFromTop(8);summary.setBounds(a.removeFromTop(195));reducedWaveforms.setBounds(a.removeFromTop(28));auto actions=a.removeFromTop(32);copy.setBounds(actions.removeFromLeft(220));if(deckPreview)deckPreview->setBounds(actions.removeFromRight(180));a.removeFromTop(6);note.setBounds(a.removeFromTop(34));a.removeFromTop(6);detail.setBounds(a);}
};
class PerformanceWindow final : public juce::DocumentWindow {
public:
    PerformancePanel* panel=nullptr;
    explicit PerformanceWindow(juce::TextButton* preview):DocumentWindow("Syzygy performance",juce::Colour(0xff17191b),DocumentWindow::closeButton){setUsingNativeTitleBar(true);panel=new PerformancePanel(preview);setContentOwned(panel,true);setResizable(true,false);setResizeLimits(680,550,1000,1000);centreWithSize(700,655);}
    void closeButtonPressed()override{panel->end();setVisible(false);}
};
}
