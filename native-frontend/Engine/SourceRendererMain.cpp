#include "FiniteRenderer.h"
#include <cstdio>

#if JUCE_WINDOWS
int wmain(int argc,wchar_t** argv) {
    juce::StringArray args;
    for(int i=1;i<argc;++i)args.add(juce::String(argv[i]));
#else
int main(int argc,char** argv) {
    juce::StringArray args;
    for(int i=1;i<argc;++i)args.add(juce::String::fromUTF8(argv[i]));
#endif
    if(args.size()!=3||args[0]!="--offline"){
        std::fputs("Usage: SyzygySourceRenderer --offline input.json output.f32\n",stderr);
        return 2;
    }
    try{
        const juce::File config(args[1]),output(args[2]);
        syzygy::renderFiniteFile(config,output);
        return 0;
    }catch(const std::exception& e){
        std::fprintf(stderr,"%s\n",e.what());
        return 1;
    }
}
