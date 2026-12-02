#pragma once
#include "EngineFileHost.h"
#include <vector>
namespace syzygy {
// A versioned, data-only snapshot of the loading DJ's effective analysis.
// Parsing/encoding and all waveform copies belong on preparation workers.
struct SharedAnalysis {
    juce::String identity,title,artist,key;
    juce::int64 frames=0;
    double sampleRate=0,bpm=0,origin=0;
    int channels=0;
    bool prepared=false,variable=false;
    std::vector<double> beats;
    std::vector<unsigned char> bands,rgb;
    juce::var hotCues;
    double duration()const{return sampleRate>0?frames/sampleRate:0;}
    juce::var record()const;
    static SharedAnalysis parse(const juce::var&,const juce::String& expectedIdentity);
    void validateAudio(juce::int64 actualFrames,double actualRate,int actualChannels)const;
};
}
