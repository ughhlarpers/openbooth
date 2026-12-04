#include <juce_gui_extra/juce_gui_extra.h>
#include <cstdlib>
#include <tuple>
#include <juce_audio_formats/juce_audio_formats.h>
#include "SyzygyFontData.h"
#include "EngineFileHost.h"
#include "ProbeStateWriterTests.h"
#include "Waveform.h"
#include "GridEditor.h"
#include "AutoCueAnalysis.h"
#include "UsbBrowser.h"
#include "LiveEngine.h"
#include "SourcePcmRetirementTest.h"
#include "SourcePreparationTest.h"
#include "Mixer.h"
#include "BeatFx.h"
#include "MidiPanel.h"
#include "TempoSlider.h"
#include "MidiInputTests.h"
#include "MidiTests.h"
#include "MappingOverlay.h"
#include "RemoteCursors.h"
#include "RoomPanel.h"
#include "RoomCodeCopyTest.h"
#include "AudioPanel.h"
#include "AudioPreferences.h"
#include "BoothViewPreferences.h"
#include "AppearancePanel.h"
#include "ProgrammeOutputPanel.h"
#include "RecordingPanel.h"
#include "RecordingRecovery.h"
#include "PerformancePanel.h"
#include "LocalSyncTimeline.h"
#include "NativeSyncStart.h"
#include "RecorderTests.h"
#include "JogController.h"
#include "GestureTests.h"
#include "RoomBridge.h"
#include "DeckStateProbe.h"
#include "SessionClock.h"
#include "ServoPolicy.h"
#include "SharedSession.h"
#include "QuantizationPreferences.h"
#include "SharedAnalysis.h"
#include "SoloCues.h"
#include "OutputDevices.h"
#include <atomic>
#include <bit>
#include <map>
#include <filesystem>

#include "WindowsM4aDecoder.h"
#include "RoomWave.h"

using namespace juce;
namespace {
File executableDirectory() { return File::getSpecialLocation(File::currentExecutableFile).getParentDirectory(); }
File resources() {
   #if JUCE_MAC
    return executableDirectory().getSiblingFile("Resources");
   #else
    return executableDirectory();
   #endif
}
File nodeFile(){return executableDirectory().getChildFile(
   #if JUCE_WINDOWS
    "node.exe"
   #else
    "node"
   #endif
);}
String collectionFileStamp(const File& file){
    const auto part=[](const File& f){std::error_code error;const auto p=std::filesystem::u8path(f.getFullPathName().toStdString());const auto time=std::filesystem::last_write_time(p,error);if(error)return String("missing");const auto size=std::filesystem::file_size(p,error);return error?String("missing"):String(static_cast<int64>(time.time_since_epoch().count()))+":"+String(static_cast<int64>(size));};
    return part(file)+"|"+part(File(file.getFullPathName()+"-wal"));
}
bool hasUsbExport(const File& root){
    for(const auto* directory:{"PIONEER/rekordbox","rekordbox",""}){
        const auto base=*directory?root.getChildFile(directory):root;
        if(base.getChildFile("export.pdb").existsAsFile()||base.getChildFile("exportLibrary.db").existsAsFile())return true;
    }
    return false;
}
var libraryRead(const String& operation,const File& root,int id,const File& temporary,File source={},std::shared_ptr<std::atomic_bool> cancelled={},String contentId={}){
    if(cancelled&&cancelled->load())throw std::runtime_error("Library read cancelled");
    const TemporaryFile output(File{},temporary.getChildFile("library-"+Uuid().toString()+".json"));
    const auto& out=output.getFile();
    StringArray args{nodeFile().getFullPathName(),resources().getChildFile(operation=="sources"||root.hasFileExtension("db")?"collection-library.mjs":"usb-library.mjs").getFullPathName(),operation,root.getFullPathName()};
    if(operation=="track")args.add(contentId.isEmpty()?String(id):contentId);else if(operation=="track-file")args.add(source.getFullPathName());args.add(out.getFullPathName());ChildProcess child;
    if(!child.start(args,ChildProcess::wantStdErr))throw std::runtime_error("Cannot start library reader");
    const auto started=Time::getMillisecondCounterHiRes();
    while(!child.waitForProcessToFinish(50)){
        if((cancelled&&cancelled->load())||Time::getMillisecondCounterHiRes()-started>30000){
            child.kill();
            child.waitForProcessToFinish(1000);
            throw std::runtime_error("Library read cancelled or timed out");
        }
    }
    if(cancelled&&cancelled->load())throw std::runtime_error("Library read cancelled");
    if(child.getExitCode()!=0)throw std::runtime_error(("Library read failed: "+child.readAllProcessOutput().substring(0,1500)).toStdString());
    return syzygy::readJson(out);
}
var usbPreparationForFile(const File& file,const File& temporary,const std::shared_ptr<std::atomic_bool>& cancelled){
    auto volume=file;
    for(int depth=0;depth<64&&volume.getParentDirectory()!=volume;++depth)volume=volume.getParentDirectory();
    if(hasUsbExport(volume))try{return libraryRead("track-file",volume,0,temporary,file,cancelled);}catch(...) {}
    return {};
}
std::vector<unsigned char> importedWaveform(const var& record,const Identifier& name,size_t stride){
    const auto field=record[name];
    if(!field.isString()||field.toString().length()>44*1024*1024)return {};
    MemoryBlock bytes;MemoryOutputStream stream(bytes,false);
    if(!Base64::convertFromBase64(stream,field.toString()))return {};
    stream.flush();
    if(bytes.isEmpty()||bytes.getSize()>32*1024*1024||bytes.getSize()%stride!=0)return {};
    const auto* p=static_cast<const unsigned char*>(bytes.getData());return {p,p+bytes.getSize()};
}
File engineFile() {
   #if JUCE_WINDOWS
    return resources().getChildFile("syzygy-engine-x64.exe");
   #else
    return resources().getChildFile("syzygy-engine");
   #endif
}
struct Track {
    File source, pcm;
    std::shared_ptr<Track> pcmOwner;
    std::shared_ptr<TemporaryFile> roomWave;
    String identity, key, analysisHash, originalIdentity;
    File sharedRecordFile;bool fromSharedAnalysis=false,ownsSource=false;
    double duration = 0, sampleRate = 0, bpm = 0, firstBeat = 0;
    int64 frames = 0;
    int channels = 0;
    bool analysisCacheHit = false;
    bool analysisWorkerInvoked=false,overviewOnly=false;
    bool prepared=false;
    String title,artist;
    syzygy::Grid grid;
    var hotCues;
    syzygy::SoloCues savedSoloCues;
    std::vector<unsigned char> bands;
    std::vector<unsigned char> rgb;
    const String& soloIdentity()const{return originalIdentity.isEmpty()?identity:originalIdentity;}
    ~Track() { if (!pcmOwner&&pcm.existsAsFile()) pcm.deleteFile();if(!pcmOwner&&ownsSource&&source.existsAsFile())source.deleteFile();if(sharedRecordFile.existsAsFile())sharedRecordFile.deleteFile(); }
};
struct LocalAnalysis {double bpm=0,origin=0,confidence=0;String key;std::vector<unsigned char> bands;std::vector<double> beats;};
constexpr int localAnalysisRevision=6;
bool isM4aSource(const File& file){return file.getFileExtension().equalsIgnoreCase(".m4a");}
LocalAnalysis readLocalAnalysis(const File& file,const Track& track,bool waveRequired=true){
    const auto require=[](bool okay,const char* why){if(!okay)throw std::runtime_error(why);};
    require(file.existsAsFile()&&file.getSize()>0&&file.getSize()<=48*1024*1024,"Invalid native analysis file size");
    const auto record=syzygy::readJson(file);
    const auto number=[](const var& v){return syzygy::eventNumber(v)&&std::isfinite(static_cast<double>(v));};
    require(record.isObject()&&number(record["version"])&&static_cast<double>(record["version"])==1&&number(record["revision"])&&static_cast<double>(record["revision"])==localAnalysisRevision,"Unsupported native analysis revision");
    require(record["identity"].isString()&&record["identity"].toString()==track.identity&&number(record["frames"])&&static_cast<double>(record["frames"])==track.frames&&number(record["rate"])&&static_cast<double>(record["rate"])==track.sampleRate&&number(record["channels"])&&static_cast<double>(record["channels"])==track.channels,"Native analysis does not match decoded audio");
    require(number(record["bpm"])&&number(record["firstBeatSec"])&&number(record["confidence"]),"Invalid native analysis timing fields");
    LocalAnalysis result;result.bpm=record["bpm"];result.origin=record["firstBeatSec"];result.confidence=record["confidence"];
    require((result.bpm==0||(result.bpm>=20&&result.bpm<=400))&&result.origin>=-86400&&result.origin<=86400&&result.confidence>=0&&result.confidence<=1&&(result.confidence<.25||result.bpm>0),"Invalid native analysis timing range");
    const auto* beats=record["beats"].getArray();
    require(record["variable"].isBool()&&beats&&beats->size()<=500000,"Invalid native beat array");
    if(static_cast<bool>(record["variable"])){
        require(result.bpm>0&&result.confidence>=.25&&beats->size()>=2,"Invalid variable native beatgrid");
        result.beats.reserve(static_cast<size_t>(beats->size()));
        for(const auto& item:*beats){
            const double beat=item;
            const double step=result.beats.empty()?0:beat-result.beats.back();
            require(number(item)&&beat>=-.10&&beat<=track.duration
                &&(result.beats.empty()?std::abs(beat-result.origin)<1e-6:step>=.15&&step<=3.)
                &&(result.beats.size()!=1||std::abs(60./step-result.bpm)<.25),
                "Invalid native beat position");
            result.beats.push_back(beat);
        }
    }else require(beats->isEmpty(),"Fixed native grid cannot contain variable beats");
    require(record["key"].isString()&&record["key"].toString().length()<=32,"Invalid native analysis key");result.key=record["key"].toString();
    require(record["threeBand"].isString()&&record["threeBand"].toString().length()<=44*1024*1024,"Invalid native waveform encoding size");
    if(!waveRequired&&record["threeBand"].toString().isEmpty())return result;
    MemoryBlock bytes;MemoryOutputStream decoded(bytes,false);const bool valid=Base64::convertFromBase64(decoded,record["threeBand"].toString());decoded.flush();
    require(valid&&bytes.getSize()>0&&bytes.getSize()<=32*1024*1024&&bytes.getSize()%3==0,"Invalid native waveform data");
    const auto* begin=static_cast<const unsigned char*>(bytes.getData());result.bands.assign(begin,begin+bytes.getSize());return result;
}
// Streaming decode to a private planar file, not four permanently retained
// AudioBuffers. Expensive hashing/decoding/analysis happens on the job thread.
struct DecodeObservation { int64 reads=0; double milliseconds=0; std::function<void()> afterHash; };
std::shared_ptr<Track> decodeTrack(const File& source, const File& tempRoot, const std::shared_ptr<std::atomic_bool>& cancelled,var prepared={},const std::optional<syzygy::SharedAnalysis>& authoritative={}, DecodeObservation* observation=nullptr) {
    const auto check=[&] {if(cancelled->load())throw std::runtime_error("Load cancelled");};
    check();
    const auto revision=[&]{return std::tuple{source.getFileIdentifier(),source.getSize(),source.getLastModificationTime()};};
    const auto originalRevision=revision();
    const auto checkSource=[&]{
        if(revision()!=originalRevision)throw std::runtime_error("Audio file changed while loading. Select it again.");
    };
    auto result = std::make_shared<Track>();
    result->source = source; result->identity = syzygy::fileHash(source);
    if(observation&&observation->afterHash)observation->afterHash();
    checkSource();
    if(authoritative&&result->identity!=authoritative->identity)throw std::runtime_error("Received audio identity changed before decoding");
    result->title=prepared["title"].toString();result->artist=prepared["artist"].toString();result->prepared=static_cast<bool>(prepared["prepared"]);
    result->hotCues=prepared["hotCues"];
    if(!authoritative){
        result->key=prepared["key"].toString();
        result->bands=importedWaveform(prepared,"threeBand",3);
        result->rgb=importedWaveform(prepared,"rgb",2);
    }
#if JUCE_WINDOWS
    if(syzygy::isM4aFile(source)){
       #if defined(SYZYGY_SOURCE_ONLY)
        constexpr auto pcmBudget=syzygy::LiveEngine::sourcePcmDecodeLimit;
       #else
        constexpr std::size_t pcmBudget=0;
       #endif
        auto decoded=syzygy::decodeM4a(source,tempRoot,cancelled,
            observation?&observation->reads:nullptr,observation?&observation->milliseconds:nullptr,pcmBudget);
        result->frames=decoded.frames;result->sampleRate=decoded.rate;result->channels=decoded.channels;
        result->duration=decoded.seconds;result->pcm=decoded.pcm;
       #if defined(SYZYGY_SOURCE_ONLY)
        if(const auto* error=syzygy::LiveEngine::sourceFormatError(result->frames,result->sampleRate,result->channels))
            throw std::runtime_error(error);
       #endif
        check();checkSource();return result;
    }
#endif
    AudioFormatManager formats; formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(source));
    if (!reader || reader->sampleRate <= 0 || reader->lengthInSamples <= 0)
        throw std::runtime_error("Unsupported audio file");
   #if !defined(SYZYGY_SOURCE_ONLY)
    if(reader->lengthInSamples>100000000)throw std::runtime_error("Oversized audio file");
   #endif
    result->frames = reader->lengthInSamples; result->sampleRate = reader->sampleRate;
    result->channels = jlimit(1, 2, static_cast<int>(reader->numChannels));
   #if defined(SYZYGY_SOURCE_ONLY)
    if(const auto* error=syzygy::LiveEngine::sourceFormatError(result->frames,result->sampleRate,result->channels))
        throw std::runtime_error(error);
   #endif
    result->duration = static_cast<double>(result->frames) / result->sampleRate;
    result->pcm = tempRoot.getNonexistentChildFile("decoded", ".f32");
    FileOutputStream output(result->pcm);
    if (!output.openedOk()) throw std::runtime_error("Cannot create private PCM file");
    const auto decodeStart=Time::getMillisecondCounterHiRes();
    AudioBuffer<float> block(result->channels, 65536);
    // Decode each block once, then write its channels into the same planar layout.
    // AudioFormatReader fills both channels; a per-channel file pass repeats codec work.
    for (int64 offset = 0; offset < result->frames; offset += block.getNumSamples()) {
        check();
        const int count = static_cast<int>(jmin<int64>(block.getNumSamples(), result->frames - offset));
        block.clear();
        if(observation)++observation->reads;
        if (!reader->read(&block, 0, count, offset, true, true))
            throw std::runtime_error(("Audio decode failed at "+String(offset)+" / "+String(result->frames)).toStdString());
        for (int channel = 0; channel < result->channels; ++channel) {
            check();
            for (int i = 0; i < count; ++i)
                if (!std::isfinite(block.getSample(channel, i))) throw std::runtime_error("Invalid audio sample");
            const auto destination=(static_cast<int64>(channel)*result->frames+offset)*static_cast<int64>(sizeof(float));
            if (!output.setPosition(destination)
                || !output.write(block.getReadPointer(channel), static_cast<size_t>(count) * sizeof(float)))
                throw std::runtime_error("PCM disk write failed");
        }
    }
    output.flush();
    if(observation)observation->milliseconds=Time::getMillisecondCounterHiRes()-decodeStart;
    check();checkSource();return result;
}
void makeLongTrackWaveform(Track& track,const std::atomic_bool& cancelled){
    constexpr double waveRate=150.;
    const auto bins=static_cast<std::size_t>(std::ceil(track.duration*waveRate));
    track.bands.assign(bins*3,0);
    BufferedInputStream input(new FileInputStream(track.pcm),256*1024,true);
    std::vector<float> samples(static_cast<std::size_t>(std::ceil(track.sampleRate/waveRate))+1);
    for(int channel=0;channel<track.channels;++channel){
        int64 offset=0;
        if(!input.setPosition(channel*track.frames*static_cast<int64>(sizeof(float))))
            throw std::runtime_error("Cannot read the long track waveform");
        for(std::size_t bin=0;bin<bins&&offset<track.frames;++bin){
            if(cancelled.load())throw std::runtime_error("Load cancelled");
            const auto end=std::min(track.frames,static_cast<int64>((bin+1)*track.sampleRate/waveRate));
            const auto count=static_cast<int>(end-offset);
            const auto bytes=count*static_cast<int>(sizeof(float));
            if(input.read(samples.data(),bytes)!=bytes)throw std::runtime_error("Cannot read the long track waveform");
            float peak=0;
            for(int i=0;i<count;++i)peak=std::max(peak,std::abs(samples[static_cast<std::size_t>(i)]));
            const auto value=static_cast<unsigned char>(std::round(jlimit(0.f,1.f,peak)*255.f));
            for(int band=0;band<3;++band)
                track.bands[3*bin+band]=std::max(track.bands[3*bin+band],value);
            offset=end;
        }
    }
}
bool completeTrack(const std::shared_ptr<Track>& result,const File& tempRoot,const std::shared_ptr<std::atomic_bool>& cancelled,var prepared={},std::optional<syzygy::SharedAnalysis> authoritative={},bool allowWorker=true){
    const auto check=[&]{if(cancelled->load())throw std::runtime_error("Load cancelled");};check();
    if(authoritative){
        authoritative->validateAudio(result->frames,result->sampleRate,result->channels);result->prepared=authoritative->prepared;result->fromSharedAnalysis=true;
        result->title=authoritative->title;result->artist=authoritative->artist;result->key=authoritative->key;result->bpm=authoritative->bpm;result->firstBeat=authoritative->origin;
        result->grid={result->bpm,result->firstBeat,std::move(authoritative->beats),authoritative->variable};result->hotCues=authoritative->hotCues;
        result->bands=std::move(authoritative->bands);result->rgb=std::move(authoritative->rgb);check();return true;
    }
    const bool hasWave=!result->bands.empty()||!result->rgb.empty();
    if(result->prepared){
        result->bpm=prepared["bpm"];result->firstBeat=prepared["firstBeatSec"];
        result->grid={result->bpm,result->firstBeat,{},static_cast<bool>(prepared["variable"])};
        if(result->grid.variable)if(auto* beats=prepared["beats"].getArray())for(const auto& b:*beats)result->grid.beats.push_back(b["timeSec"]);
        if(hasWave){check();return true;}
    }
    const auto cacheHome=SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME","");
    const auto cache = (cacheHome.isEmpty()?File::getSpecialLocation(File::userApplicationDataDirectory):File(cacheHome))
        .getChildFile("SyzygyNativePreview/analysis-v1-r"+String(localAnalysisRevision));
    const auto fullFile=cache.getChildFile(result->identity+".json");
    const auto jsonFile=hasWave?cache.getChildFile(result->identity+".timing.json"):
        result->prepared?cache.getChildFile(result->identity+".wave.json"):fullFile;
    std::optional<LocalAnalysis> analysis;
    auto usedCacheFile=jsonFile;
    if(jsonFile.existsAsFile())try{analysis=readLocalAnalysis(jsonFile,*result,!hasWave);}catch(const std::exception&){}
    // Full analysis can fill either missing component. Imported data still wins.
    if(!analysis&&jsonFile!=fullFile&&fullFile.existsAsFile())try{
        analysis=readLocalAnalysis(fullFile,*result);
        usedCacheFile=fullFile;
    }catch(const std::exception&){}
    const bool cacheValid=analysis.has_value();
    if (!cacheValid) {
        // The analysis worker retains whole channels. Long mixes with no
        // imported analysis can still play and show real peaks without it.
        const bool largeForAnalysis=result->frames>100000000
            ||result->frames*result->channels*static_cast<int64>(sizeof(float))>512ll*1024*1024;
        if(largeForAnalysis){
            if(!hasWave)makeLongTrackWaveform(*result,*cancelled);
            result->overviewOnly=!result->prepared;
            return true;
        }
        if(!allowWorker)return false;
        const TemporaryFile generatedFile(File{},tempRoot.getNonexistentChildFile("analysis", ".json"));
        const auto& temporary=generatedFile.getFile();
        result->analysisWorkerInvoked=true;
        ChildProcess process;
        const auto node = nodeFile();
        if (!process.start(StringArray{node.getFullPathName(), resources().getChildFile("analyze.cjs").getFullPathName(),
                result->pcm.getFullPathName(), String(result->sampleRate), String(result->frames),
                String(result->channels), result->identity, temporary.getFullPathName(),
                hasWave?"timing-only":result->prepared?"wave-only":"full"}, 0))
            throw std::runtime_error("Cannot start existing analysis worker");
        const auto start=Time::getMillisecondCounterHiRes();
        while(!process.waitForProcessToFinish(50)) {
            if(cancelled->load() || Time::getMillisecondCounterHiRes()-start>180000) {
                process.kill();throw std::runtime_error(cancelled->load()?"Load cancelled":"Analysis timed out");
            }
        }
        if (process.getExitCode() != 0 || !temporary.existsAsFile()) throw std::runtime_error("Analysis worker failed");
        auto generated=readLocalAnalysis(temporary,*result,!hasWave);check();
        analysis=std::move(generated);
        // Stage beside the cache entry so publishing never copies directly into a visible JSON file.
        // Cache persistence is optional once the worker output has been validated.
        if (cache.createDirectory().wasOk()&&!jsonFile.isDirectory()) {
            const TemporaryFile staged(jsonFile, cache.getChildFile("analysis-" + Uuid().toString() + ".tmp"));
            if (temporary.copyFileTo(staged.getFile())) {
                check();
                staged.getFile().replaceFileIn(jsonFile);
            }
        }
    }
    result->analysisCacheHit=cacheValid;
    if(!hasWave)result->bands=std::move(analysis->bands);
    if(!result->prepared&&analysis->confidence>=.25){result->bpm=analysis->bpm;result->firstBeat=analysis->origin;}
    if(!result->prepared){
        if(result->key.isEmpty())result->key=analysis->key;
        const bool variable=!analysis->beats.empty();
        result->grid={result->bpm,result->firstBeat,std::move(analysis->beats),variable};
    }
    // Bounded, preview-owned metadata cache. Decoded PCM is never cached here.
    auto files=cache.findChildFiles(File::findFiles,false,"*.json");
    std::sort(files.begin(),files.end(),[](const File& a,const File& b){return a.getLastModificationTime()<b.getLastModificationTime();});
    int64 total=0;for(const auto& f:files)total+=f.getSize();int remaining=files.size();
    for(const auto& f:files)if((remaining>128 || total>64*1024*1024) && f!=usedCacheFile) {
        const auto size=f.getSize();if(f.deleteFile()){total-=size;--remaining;}
    }
    check();
    return true;
}
std::shared_ptr<Track> loadTrack(const File& source, const File& tempRoot, const std::shared_ptr<std::atomic_bool>& cancelled,var prepared={},std::optional<syzygy::SharedAnalysis> authoritative={}) {
    auto result=decodeTrack(source,tempRoot,cancelled,prepared,authoritative);
    completeTrack(result,tempRoot,cancelled,prepared,std::move(authoritative));return result;
}
void adoptRoomWave(Track& track,std::shared_ptr<TemporaryFile> wave){
    if(track.title.isEmpty())track.title=track.source.getFileNameWithoutExtension();
    track.originalIdentity=track.identity;
    track.roomWave=std::move(wave);
    track.source=track.roomWave->getFile();
    track.identity=syzygy::fileHash(track.source);
}
std::shared_ptr<Track> prepareRoomM4a(const File& source,const File& temporary,
                                      const std::shared_ptr<std::atomic_bool>& cancelled,const var& preparation){
    auto track=decodeTrack(source,temporary,cancelled,preparation);
    auto wave=syzygy::writeRoomWave(track->pcm,temporary,track->frames,track->sampleRate,track->channels,*cancelled);
    completeTrack(track,temporary,cancelled,preparation);
    track->savedSoloCues=syzygy::readSoloCues(syzygy::soloCueFolder(track->soloIdentity()),track->duration);
    adoptRoomWave(*track,std::move(wave));
    return track;
}

class AppTextLookAndFeel : public LookAndFeel_V4 {
    std::array<Typeface::Ptr,4> textFaces{
        Typeface::createSystemTypefaceFor(SyzygyFontData::ChakraPetchRegular_ttf,SyzygyFontData::ChakraPetchRegular_ttfSize),
        Typeface::createSystemTypefaceFor(SyzygyFontData::ChakraPetchItalic_ttf,SyzygyFontData::ChakraPetchItalic_ttfSize),
        Typeface::createSystemTypefaceFor(SyzygyFontData::ChakraPetchBold_ttf,SyzygyFontData::ChakraPetchBold_ttfSize),
        Typeface::createSystemTypefaceFor(SyzygyFontData::ChakraPetchBoldItalic_ttf,SyzygyFontData::ChakraPetchBoldItalic_ttfSize)};
public:
    Typeface::Ptr getTypefaceForFont(const Font& font) override {
        if(font.getTypefaceName()==Font::getDefaultSansSerifFontName()||font.getTypefaceName()==Font::getSystemUIFontName()){
            const auto& face=textFaces[static_cast<size_t>(font.isBold()?2:0)+static_cast<size_t>(font.isItalic())];
            if(face)return face;
        }
        return LookAndFeel_V4::getTypefaceForFont(font);
    }
};

class Skin : public LookAndFeel_V4 {
public:
    static constexpr juce_wchar playSymbol=0xe037, pauseSymbol=0xe034, recordSymbol=0xe061,
        settingsSymbol=0xe8b8;
    void usePalette(const syzygy::BoothAppearance& appearance){
        using R=syzygy::ThemeRole;
        const auto c=[&](R role){return appearance.colour(role);};
        for(size_t i=0;i<syzygy::themeSwatches.size();++i){
            const auto role=static_cast<R>(i);
            const auto id=syzygy::themeColourId(role);
            const bool importedTint=role==R::importedWaveTint||(role>=R::cueA&&role<=R::cueH);
            if(importedTint&&!appearance.active()[i])setColour(id,Colours::transparentBlack);
            else setColour(id,c(role));
        }
        accent=c(R::accent);
        setColourScheme(ColourScheme(c(R::panel),c(R::raised),c(R::panel),c(R::border),
            c(R::text),c(R::accent),c(R::text),c(R::selection),c(R::text)));
        setColour(TextButton::buttonColourId,c(R::control));
        setColour(TextButton::buttonOnColourId,c(R::selection));
        setColour(TextButton::textColourOffId,c(R::text));
        setColour(TextButton::textColourOnId,c(R::text));
        setColour(Label::textColourId,c(R::text));
        setColour(ToggleButton::textColourId,c(R::text));
        setColour(ComboBox::backgroundColourId,c(R::raised));
        setColour(ComboBox::textColourId,c(R::text));
        setColour(ComboBox::arrowColourId,c(R::text));
        setColour(ComboBox::outlineColourId,c(R::border));
        setColour(PopupMenu::backgroundColourId,c(R::panel));
        setColour(PopupMenu::textColourId,c(R::text));
        setColour(PopupMenu::highlightedBackgroundColourId,c(R::selection));
        setColour(PopupMenu::highlightedTextColourId,c(R::text));
        setColour(TextEditor::backgroundColourId,c(R::raised));
        setColour(TextEditor::textColourId,c(R::text));
        setColour(TextEditor::outlineColourId,c(R::border));
        setColour(TextEditor::highlightColourId,c(R::selection));
        setColour(TextEditor::highlightedTextColourId,c(R::text));
        setColour(ListBox::backgroundColourId,c(R::panel));
        setColour(TableHeaderComponent::backgroundColourId,c(R::raised));
        setColour(TableHeaderComponent::textColourId,c(R::text));
        setColour(TableHeaderComponent::outlineColourId,c(R::border));
        setColour(Slider::thumbColourId,accent);
        setColour(Slider::rotarySliderFillColourId,accent);
        setColour(Slider::textBoxTextColourId,c(R::text));
    }
    std::unique_ptr<Drawable> menuIcon(juce_wchar code){
        if(!symbols)return {};
        Image image(Image::ARGB,24,24,true);
        Graphics graphics(image);
        graphics.setColour(findColour(TextButton::textColourOffId));
        graphics.setFont(Font(FontOptions(symbols).withHeight(19.f)));
        graphics.drawText(String::charToString(code),image.getBounds(),Justification::centred,false);
        auto icon=std::make_unique<DrawableImage>();
        icon->setImage(image);
        return icon;
    }
    const Typeface::Ptr symbols=Typeface::createSystemTypefaceFor(
        SyzygyFontData::MaterialSymbolsRoundedRegular_ttf,SyzygyFontData::MaterialSymbolsRoundedRegular_ttfSize);
    Colour accent{0xff7be0bd};
    Font getTextButtonFont(TextButton&,int height)override{return Font(FontOptions(jlimit(10.f,15.f,height*.44f),Font::bold));}
    Font getComboBoxFont(ComboBox& box)override{return Font(FontOptions(jlimit(10.f,14.f,box.getHeight()*.48f)));}
    void drawButtonText(Graphics& g,TextButton& button,bool,bool)override{
        auto face=getTextButtonFont(button,button.getHeight());
        auto label=button.getButtonText();
        auto bounds=button.getLocalBounds().reduced(3,2);
        int lines=1;
        if(button.getWidth()<40&&button.getProperties()[syzygy::SoundColorFx::compactCaptionProperty]==var(true)){
            face.setHeight(9.f);
            bounds=button.getLocalBounds().reduced(1,2);
            if(label=="DUB ECHO"&&GlyphArrangement::getStringWidthInt(face,label)>bounds.getWidth()){
                label="DUB\nECHO";
                lines=2;
            }
        }
        g.setColour(button.findColour(button.getToggleState()?TextButton::textColourOnId:TextButton::textColourOffId).withMultipliedAlpha(button.isEnabled()?1.f:.5f));
        const juce_wchar icon=label=="PLAY"?playSymbol:label=="PAUSE"?pauseSymbol:label=="REC"?recordSymbol:label=="Settings"?settingsSymbol:0;
        if(icon!=0&&symbols){
            const int iconSize=jmin(16,bounds.getHeight());
            const int textWidth=GlyphArrangement::getStringWidthInt(face,label);
            if(bounds.getWidth()>=iconSize+5+textWidth){
                bounds=bounds.withSizeKeepingCentre(iconSize+5+textWidth,bounds.getHeight());
                g.setFont(Font(FontOptions(symbols).withHeight(static_cast<float>(iconSize))));
                g.drawText(String::charToString(icon),bounds.removeFromLeft(iconSize),Justification::centred,false);
                bounds.removeFromLeft(5);
            }
        }
        g.setFont(face);
        g.drawFittedText(label,bounds,Justification::centred,lines,.8f);
    }
    void drawButtonBackground(Graphics& g, Button& button, const Colour& base, bool hover, bool down) override {
        const auto bounds=button.getLocalBounds().toFloat().reduced(.5f);
        const bool playing=button.getButtonText()=="PAUSE";
        const auto face=playing?syzygy::themeColour(button,syzygy::ThemeRole::selection):base;
        g.setColour(down?face.brighter(.30f):hover?face.brighter(.15f):face);
        g.fillRoundedRectangle(bounds,3);
        if(playing||button.hasKeyboardFocus(false)){
            g.setColour(accent);
            g.drawRoundedRectangle(bounds,3,1.4f);
        }
    }
    Skin(){usePalette({});}
    void drawLinearSlider(Graphics& g,int x,int y,int width,int height,float position,float,float,Slider::SliderStyle style,Slider& slider)override {
        g.setColour(syzygy::themeColour(slider,syzygy::ThemeRole::well));
        if(style==Slider::LinearVertical){const auto centre=static_cast<float>(x)+width*.5f;g.fillRoundedRectangle(centre-2,static_cast<float>(y),4,static_cast<float>(height),2);
            g.setColour(syzygy::themeColour(slider,syzygy::ThemeRole::muted));g.fillRoundedRectangle(centre-13,position-4,26,8,1);}
        else {g.fillRoundedRectangle(static_cast<float>(x),static_cast<float>(y)+height*.5f-2,static_cast<float>(width),4,2);g.setColour(slider.findColour(Slider::thumbColourId));g.fillRoundedRectangle(position-4,static_cast<float>(y)+height*.5f-7,8,14,2);}
    }
    void drawRotarySlider(Graphics& g, int x, int y, int width, int height, float position,
                         float start, float end, Slider& slider) override {
        const auto bounds=juce::Rectangle<float>(static_cast<float>(x),static_cast<float>(y),
            static_cast<float>(width),static_cast<float>(height));
        const auto half=jmin(bounds.getWidth(),bounds.getHeight())*.5f;
        const auto radius=half-jlimit(1.f,4.f,half*.09f);
        if(radius<=2.f)return;
        const Graphics::ScopedSaveState state(g);
        if(!slider.isEnabled())g.setOpacity(.48f);
        const auto centre = bounds.getCentre();
        const auto circle=[centre,radius](float scale){
            const auto edge=radius*scale;
            return juce::Rectangle<float>(centre.x-edge,centre.y-edge,edge*2,edge*2);
        };
        g.setColour(syzygy::themeColour(slider,syzygy::ThemeRole::well));g.fillEllipse(circle(1.f));
        const auto cap=circle(.69f);
        g.setColour(syzygy::themeColour(slider,syzygy::ThemeRole::knob));g.fillEllipse(cap);
        const auto angle=start+position*(end-start),ring=radius*.86f;
        const auto weight=jlimit(1.25f,3.f,radius*.105f);
        const auto drawArc=[&](float limit,Colour colour){
            if(limit<=start)return;
            Path arc;arc.addCentredArc(centre.x,centre.y,ring,ring,0,start,limit,true);
            g.setColour(colour);g.strokePath(arc,PathStrokeType(weight,PathStrokeType::curved,PathStrokeType::rounded));
        };
        drawArc(end,syzygy::themeColour(slider,syzygy::ThemeRole::knobRing));
        const auto tint=slider.findColour(Slider::rotarySliderFillColourId);
        drawArc(angle,tint);
        const float signal=static_cast<int>(slider.getProperties()["signalLevel"])*.01f;
        if(signal>0){
            Path meter;
            meter.addCentredArc(centre.x,centre.y,radius*.60f,radius*.60f,0,start,start+signal*(end-start),true);
            g.setColour(tint.withAlpha(.9f));g.strokePath(meter,PathStrokeType(weight*.75f));
        }
        g.setColour(syzygy::themeColour(slider,syzygy::ThemeRole::text));
        g.drawLine(centre.x+std::sin(angle)*radius*.28f,centre.y-std::cos(angle)*radius*.28f,
                   centre.x+std::sin(angle)*radius*.55f,centre.y-std::cos(angle)*radius*.55f,weight);
    }
};
void themeWindow(DocumentWindow& window,Skin& skin){
    using R=syzygy::ThemeRole;
    const auto background=skin.findColour(syzygy::themeColourId(R::ribbon));
    const auto foreground=skin.findColour(syzygy::themeColourId(R::text));
    window.sendLookAndFeelChange();
    window.setBackgroundColour(background);
    window.setColour(DocumentWindow::textColourId,foreground);
   #if JUCE_WINDOWS
    if(window.isUsingNativeTitleBar()){
        static const auto dwm=::LoadLibraryExW(L"dwmapi.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        using SetAttribute=HRESULT (WINAPI *)(HWND,DWORD,LPCVOID,DWORD);
        static const auto setAttribute=dwm?reinterpret_cast<SetAttribute>(
            ::GetProcAddress(dwm,"DwmSetWindowAttribute")):nullptr;
        if(auto* peer=window.getPeer();peer&&setAttribute){
            const auto rgb=[](Colour value){return RGB(value.getRed(),value.getGreen(),value.getBlue());};
            const auto handle=static_cast<HWND>(peer->getNativeHandle());
            const auto caption=rgb(background),text=rgb(foreground);
            if(SUCCEEDED(setAttribute(handle,35,&caption,sizeof(caption)))
                &&SUCCEEDED(setAttribute(handle,36,&text,sizeof(text))))return;
        }
        window.setUsingNativeTitleBar(false);
    }
   #endif
}
struct Deck : Component, FileDragAndDropTarget, DragAndDropTarget {
    syzygy::Waveform wave, overview;
    syzygy::GridEditor grid;
    TextButton zoomOut{"-"},zoomIn{"+"};
    TextButton loopA{"4 BEAT"},loopB{"x2"};
    TextButton unload{"UNLOAD"},play{"PLAY"},cueButton{"CUE"},loop{"LOOP 4"},loopHalf{"/2"},loopTwice{"x2"},edit{"GRID"};
    TextButton syncButton{"SYNC"},masterButton{"MASTER"};
    TextButton quantize{"Q"};
    ComboBox quantizeDivision;
    ComboBox deckPanel;
    TextButton retryTransfer{"RETRY TRANSFER"};std::function<void()> onRetryTransfer;
    std::function<void()> onQuantization;
    syzygy::QuantizationSetting quantization()const{return {jlimit(1,6,quantizeDivision.getSelectedId()),quantize.getToggleState()};}
    void applyQuantization(int value){const auto q=syzygy::QuantizationSetting::decode(value);quantize.setToggleState(q.enabled,dontSendNotification);quantizeDivision.setSelectedId(q.division,dontSendNotification);}
    TextButton minus{"-"},plus{"+"},vinyl{"VINYL"},jumpBack{"J-"},jumpForward{"J+"};
    ComboBox jumpSize;
    TextButton autoLoop{"AUTO LOOP"},loopSize{"4 BEATS"};
    syzygy::JogController jog;
    std::function<void(bool,bool,double,bool)> onJog;
    bool hasLoop=false,minusHeld=false,plusHeld=false;
    int loopAdjust=0,gestureKind=0;
    double jogDisplayUntil=0,gestureBase=0,gestureGridDelta=0;
    std::array<TextButton,8> hot;
    std::array<std::optional<double>,8> hotLoopEnds;
    static std::array<Colour,8> defaultHotColors(){return {Colour(0xffe7463d),Colour(0xfff28c32),Colour(0xffffd85a),Colour(0xfff2e9c8),Colour(0xff5db1d1),Colour(0xff3567ad),Colour(0xff65528d),Colour(0xff4e8b78)};}
    std::array<Colour,8> hotColors=defaultHotColors();
    Label title,metadata,badge,trackTempo,trackTime,trackKey,zoomLabel,cueCountdown;
    bool cueGridUsable=false,autoCueRequested=false,autoCueOnLoad=false;
    uint64_t autoCueRevision=0;
    TextButton autoCues{"AUTO CUES"};
    std::array<var,4> suggestions;
    std::shared_ptr<std::atomic_bool> autoCueCancellation;
    std::function<void()> onGenerateAutoCues,onToggleAutoCues;
    std::function<bool()> canEditAutoCues;
    std::function<bool(size_t,const var&)> onEditSuggestion,onAcceptSuggestion;
    void cancelAutoCueJob(){
        if(autoCueCancellation)autoCueCancellation->store(true);
        autoCueCancellation.reset();
        autoCueRequested=false;
        ++autoCueRevision;
    }
    syzygy::HarmonicKey harmonicKey;
    std::function<void()> onHarmonicKeyChange;
    int64 displayedRemaining=-1,displayedDuration=-1;
    syzygy::BoothViewPreferences viewPreferences;
    String loadError;
    File loadSource;
    std::shared_ptr<Track> track,pendingAnalysis;
    bool analysisInFlight=false;
    String analysisError;
    uint64_t generation=0;
    bool stagingReplacement=false;
    std::shared_ptr<std::atomic_bool> activeAnalysisCancellation;
    void cancelActiveAnalysis(){
        if(activeAnalysisCancellation)activeAnalysisCancellation->store(true);
        activeAnalysisCancellation.reset();
    }
    bool playing=false,engineReady=false,gridOpen=false,settingGrid=false,cueWasPlaying=false,cueHeld=false;
    double cuePoint=0,playbackRate=1,nominalRate=1,loopBeats=4;
    bool transportStateHandled=false,queuedStart=false,startupPending=false;
    void setAudioPending(bool on){startupPending=on;play.setButtonText(on?"STARTING":queuedStart?"QUEUED":playing?"PAUSE":"PLAY");}
    std::function<void(File)> onLoad;
    std::function<void(File,int,String)> onUsbDrop;
    bool trackDragOver=false;
    String draggedTitle;
    std::function<void()> onUsb,onUnload,onGridEdit,onGridView,onGridLiveEdit;
    std::function<void()> onLoopTooLong;
    std::function<void(String)> onLoop;
    std::function<bool(size_t)> onHotTrigger;
    std::function<double()> positionNow;
    std::function<void(double)> onSeek;
    std::function<void(double)> onBeatJump;
    std::function<bool(double,bool,bool)> onTransport;
    std::function<bool()> sharedTransportActive;
    std::function<bool(size_t,const var&)> onHotEdit;
    std::function<bool(double)> onCuePointEdit;
    std::array<String,8> hotLabels;
    Deck(){
        addAndMakeVisible(syncButton);addAndMakeVisible(masterButton);syncButton.setClickingTogglesState(true);syncButton.setTooltip("Match this deck to the playing tempo master");masterButton.setTooltip("Use this deck as the tempo master");masterButton.setColour(TextButton::buttonOnColourId,Colour(0xff806123));
        addAndMakeVisible(deckPanel);
        deckPanel.addItemList({"Hot cues","Loops","Beat jump","Options"},1);
        deckPanel.setSelectedId(1,dontSendNotification);
        deckPanel.setTitle("Deck controls");
        deckPanel.setTooltip("Show hot cues, loop controls, beat jumps or deck options");
        unload.setButtonText("EJECT");
        for(auto* c:std::initializer_list<Component*>{&vinyl,&jumpBack,&jumpForward,&jumpSize,&title,&badge,&metadata,&trackTempo,&trackTime,&trackKey,&wave,&overview,&zoomLabel,&zoomOut,&zoomIn,&loopA,&loopB,&unload,&play,&cueButton,&loop,&loopHalf,&loopTwice,&edit,&quantize,&quantizeDivision})addAndMakeVisible(c);
        const char* divisions[]={"1/8","1/4","1/2","1 beat","1 bar","4 bars"};for(int i=0;i<6;++i)quantizeDivision.addItem(divisions[i],i+1);quantizeDivision.setSelectedId(4,dontSendNotification);
        quantize.setClickingTogglesState(true);quantize.setTooltip("Quantize musical actions to the selected division");quantizeDivision.setTooltip("Quantization division; beat jumps use at most one beat");
        quantize.onClick=[this]{if(onQuantization)onQuantization();};quantizeDivision.onChange=[this]{if(onQuantization)onQuantization();};
        addChildComponent(retryTransfer);retryTransfer.setTooltip("Try downloading this shared track again");retryTransfer.onClick=[this]{if(onRetryTransfer)onRetryTransfer();};
        addChildComponent(grid);
        overview.overview=true;
        addChildComponent(cueCountdown);
        addChildComponent(autoCues);
        autoCues.setTooltip("Generate House cue suggestions or change auto-generation for this deck");
        autoCues.onClick=[this]{showAutoCueMenu();};
        cueCountdown.setTitle("Next hot cue");
        cueCountdown.setFont(FontOptions(12.f,Font::bold));
        cueCountdown.setJustificationType(Justification::centredRight);
        overview.setTooltip("Click or drag to seek through the track. Scroll to zoom the detail waveform.");
        overview.onOverviewZoom=[this](int step){wave.zoomBy(step);};
        zoomLabel.setText("ZOOM",dontSendNotification);
        zoomLabel.setJustificationType(Justification::centred);
        zoomLabel.setFont(FontOptions(9.f));
        zoomLabel.setColour(Label::textColourId,Colour(0xffb8bec5));
        for(auto* label:{&trackTempo,&trackTime,&trackKey}){
            label->setJustificationType(Justification::centred);
            label->setBorderSize({0,0,0,0});
            label->setFont(FontOptions(11.f,Font::bold));
        }
        trackTempo.setTitle("Track BPM");
        trackTime.setTitle("Track time remaining and duration");
        trackTime.setTooltip("Track time remaining / total duration");
        trackKey.setTitle("Track key");
        overview.onSeek=[this](double value){seek(value);};
        zoomOut.setTooltip("Zoom out on this waveform");zoomIn.setTooltip("Zoom in on this waveform");
        zoomOut.onClick=[this]{wave.zoomBy(-1);};zoomIn.onClick=[this]{wave.zoomBy(1);};
        title.setText("No track loaded",dontSendNotification);
        title.setFont(FontOptions(16.f,Font::bold));
        metadata.setColour(Label::textColourId,Colour(0xffa4a5a6));
        vinyl.setClickingTogglesState(true);vinyl.setToggleState(true,dontSendNotification);vinyl.setTooltip("VINYL on: top touch scratches; off: platter bends pitch");
        minus.setTooltip("Smooth nudge slower; Shift for fine bend");plus.setTooltip("Smooth nudge faster; Shift for fine bend");
        for(size_t i=0;i<syzygy::beatJumpSizes.size();++i)jumpSize.addItem(syzygy::beatJumpSizes[i].label,static_cast<int>(i+1));
        jumpSize.setSelectedId(7,dontSendNotification);
        jumpBack.setTooltip("Beat jump backward by selected length");jumpForward.setTooltip("Beat jump forward by selected length");jumpBack.onClick=[this]{beatJump(-1);};jumpForward.onClick=[this]{beatJump(1);};
        jog.command=[this](bool active,bool scratch,double hand,bool deadStop){jogDisplayUntil=Time::getMillisecondCounterHiRes()+250;if(onJog)onJog(active,scratch,hand,deadStop);unload.setEnabled(!playing&&!active);};
        minus.onStateChange=[this]{if(minusHeld==minus.isDown())return;minusHeld=minus.isDown();nudge(-1,minusHeld,ModifierKeys::getCurrentModifiersRealtime().isShiftDown());};plus.onStateChange=[this]{if(plusHeld==plus.isDown())return;plusHeld=plus.isDown();nudge(1,plusHeld,ModifierKeys::getCurrentModifiersRealtime().isShiftDown());};

        wave.onGestureStart=[this]{if(!track)return false;if(loopAdjust){gestureKind=2;gestureBase=loopAdjust==1?wave.loopStart:wave.loopEnd;return true;}if(gridOpen){gestureKind=1;gestureGridDelta=0;grid.remember();return true;}if(!engineReady)return false;gestureKind=0;jog.beginScrub(Time::getMillisecondCounterHiRes());return true;};
        wave.onGestureChange=[this](double delta){
            if(gestureKind==1){
                // The pointer reports distance from mouse-down. Apply only
                // the new motion so a peer's recent grid edit stays in place.
                const auto step=delta-gestureGridDelta;
                gestureGridDelta=delta;
                if(step==0)return;
                grid.value.origin+=step;
                for(auto& beat:grid.value.beats)beat+=step;
                {ScopedValueSetter<bool> setting(settingGrid,true);grid.notify();}
                if(onGridLiveEdit)onGridLiveEdit();
            }else if(gestureKind==2)adjustBoundary(gestureBase+delta);
            else jog.scrubTo(delta,Time::getMillisecondCounterHiRes());
        };
        wave.onGestureEnd=[this]{if(gestureKind==1){if(onGridEdit)onGridEdit();}else if(gestureKind==0&&jog.scrubbing())jog.end(Time::getMillisecondCounterHiRes(),true);};
        play.onClick=[this]{
            if(cueHeld&&playing){cueWasPlaying=true;return;}
            // With local output off, PLAY follows a queued room launch.
            // Cancel the queue only when this deck is ready.
            const bool cancelQueued=queuedStart&&engineReady;
            transport(currentPosition(),!(playing||cancelQueued||startupPending),false);
        };
        cueButton.setTooltip("Hold to audition the cue; Shift-click sets cue at the playhead");
        cueButton.onStateChange=[this]{cuePress(cueButton.isDown(),ModifierKeys::getCurrentModifiersRealtime().isShiftDown());};
        loopA.onClick=[this]{dedicatedBeatLoop(false);};
        loopB.onClick=[this]{if(wave.loopActive)dedicatedBeatLoop(true);};
        loop.onClick=[this]{reloop();};
        addAndMakeVisible(autoLoop);
        autoLoop.setTooltip("Catch a loop at the playhead using the current quantization, or exit the active loop");
        autoLoop.setEnabled(false);
        autoLoop.onClick=[this]{toggleLoop();};
        addAndMakeVisible(loopSize);
        loopSize.setTooltip("Choose a fixed loop length");
        loopSize.setEnabled(false);
        loopSize.onClick=[this]{
            PopupMenu menu;
            int item=1;
            for(const auto& size:syzygy::beatLoopSizes)
                menu.addItem(item++,String(size.label)+(size.beats==1?" beat":" beats"),true,
                             std::abs(loopBeats-size.beats)<1e-8);
            menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&loopSize),loopSizeMenuCallback());
        };
        loopHalf.onClick=[this]{resizeLoop(.5);};loopTwice.onClick=[this]{resizeLoop(2);};
        refreshLoopButtons();
        edit.onClick=[this]{wave.endGesture();jog.end(Time::getMillisecondCounterHiRes(),true);gridOpen=!gridOpen;grid.setVisible(gridOpen);resized();if(onGridView)onGridView();};
        grid.position=[this]{return currentPosition();};grid.changed=[this]{wave.bpm=overview.bpm=grid.value.bpm;wave.firstBeat=overview.firstBeat=grid.value.origin;
            wave.beatTimes=overview.beatTimes=grid.value.variable?grid.value.beats:std::vector<double>{};wave.repaint();overview.repaint();
            quantize.setEnabled(grid.value.bpm>0);loopHalf.setEnabled(grid.value.bpm>0);loopTwice.setEnabled(grid.value.bpm>0);refreshLoopButtons();cueGridUsable=syzygy::usableCueGrid(grid.value);refreshMetadata();if(!settingGrid&&onGridEdit)onGridEdit();};
        for(size_t i=0;i<hot.size();++i){addAndMakeVisible(hot[i]);hot[i].setButtonText(String::charToString(static_cast<juce_wchar>('A'+i)));
            hot[i].setTooltip("Set or trigger cue; Ctrl replaces at playhead; Shift deletes");hot[i].onClick=[this,i]{
                const auto modifiers=ModifierKeys::getCurrentModifiersRealtime();
                if(i<suggestions.size()&&!wave.hotCues[i]&&suggestions[i].isObject()&&!modifiers.isCtrlDown()&&!modifiers.isShiftDown())
                    showSuggestionMenu(i);
                else activateHot(i,modifiers.isCtrlDown(),modifiers.isShiftDown());};}
        unload.onClick=[this]{if(jog.active())return;cancelAutoCueJob();suggestions={};pendingAnalysis.reset();analysisInFlight=false;analysisError.clear();showTransferRetry(false);loadError.clear();loadSource=File{};metadata.setTooltip({});wave.endGesture();++generation;clearTrackLoop();if(onUnload)onUnload();track.reset();playing=false;cueHeld=cueWasPlaying=false;engineReady=false;wave.clearWaveData();overview.clearWaveData();
            wave.duration=overview.duration=0;wave.hotCues={};overview.hotCues={};hotLoopEnds={};hotLabels={};applyCuePoint(0);settingGrid=true;grid.setGrid({});settingGrid=false;grid.setEnabled(false);metadata.setText({},dontSendNotification);wave.status=syzygy::Waveform::dropHint;play.setButtonText("PLAY");title.setText("No track loaded",dontSendNotification);
            refreshLoopButtons();refreshHot();refreshTrackDetails();resized();repaint();};
    }
    void applyCuePoint(double value){cuePoint=jlimit(0.,track?track->duration:0.,value);cueButton.setTooltip("Cue at "+String(cuePoint,3)+" s; hold to audition, Shift-click sets at playhead");}
    bool editCuePoint(double value){if(!track||!std::isfinite(value))return false;value=jlimit(0.,track->duration,value);if(onCuePointEdit)return onCuePointEdit(value);applyCuePoint(value);return true;}
    bool setCueAtPlayhead(){const auto point=currentPosition();return editCuePoint(point)&&transport(point,false,true);}
    void cuePress(bool held,bool shift=false){if(held==cueHeld)return;cueHeld=held;
        if(held){cueWasPlaying=playing;if(shift){if(!setCueAtPlayhead())cueWasPlaying=true;}else if(!transport(cuePoint,!playing,true))cueWasPlaying=true;}else if(!cueWasPlaying)transport(cuePoint,false,true);
    }
    static var cueColorRecord(Colour color){return syzygy::object({{"r",static_cast<int>(color.getRed())},{"g",static_cast<int>(color.getGreen())},{"b",static_cast<int>(color.getBlue())}});}
    static Colour cueColor(const var& color){return Colour::fromRGB(static_cast<uint8>(static_cast<int>(color["r"])),static_cast<uint8>(static_cast<int>(color["g"])),static_cast<uint8>(static_cast<int>(color["b"])));}
    static var cueRecord(double point,const String& label,const var& color,const var& loopEnd){
        auto result=syzygy::object({{"timeSec",point},{"comment",label},{"color",color}});
        if(!loopEnd.isVoid())result.getDynamicObject()->setProperty("loopTimeSec",static_cast<double>(loopEnd));
        return result;
    }
    static syzygy::SoloCues preparedHotSlots(const var& bank){
        syzygy::SoloCues slots;
        auto colors=defaultHotColors();
        if(auto* rows=bank.getArray())for(const auto& cue:*rows){
            const int slot=static_cast<int>(cue["hotCue"])-1;
            if(!isPositiveAndBelow(slot,static_cast<int>(slots.size())))continue;
            const auto color=cue["color"];
            auto& normalized=colors[static_cast<size_t>(slot)];
            if(static_cast<int>(color["r"])+static_cast<int>(color["g"])+static_cast<int>(color["b"])!=0)normalized=cueColor(color);
            slots[static_cast<size_t>(slot)]=cueRecord(cue["timeSec"],cue["comment"].toString(),cueColorRecord(normalized),cue["loopTimeSec"]);
        }
        return slots;
    }
    void showAutoCueMenu(){
        const bool editable=canEditAutoCues&&canEditAutoCues();
        PopupMenu menu;
        menu.addItem(1,"Generate Auto Cues (House)",editable);
        menu.addItem(2,"Auto-generate on load for this deck",true,autoCueOnLoad);
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(autoCues),
            [safe=SafePointer<Deck>(this)](int item){
                if(!safe)return;
                if(item==1&&safe->onGenerateAutoCues)safe->onGenerateAutoCues();
                if(item==2&&safe->onToggleAutoCues)safe->onToggleAutoCues();
            });
    }
    void applySuggestion(size_t slot,const var& cue){
        suggestions[slot]=cue;
        refreshHot();
        resized();
    }
    bool auditionSuggestion(double time){
        if(playing||queuedStart||startupPending||wave.loopActive||!engineReady||
           (sharedTransportActive&&sharedTransportActive()))return false;
        return transport(time,true,true);
    }
    void showSuggestionMenu(size_t slot){
        const auto cue=suggestions[slot];
        const bool editable=canEditAutoCues&&canEditAutoCues();
        const bool audition=!playing&&!queuedStart&&!startupPending&&!wave.loopActive&&engineReady&&
                            !(sharedTransportActive&&sharedTransportActive());
        PopupMenu menu;
        menu.addSectionHeader(cue["comment"].toString()+" · suggestion");
        menu.addItem(1,"Audition from here",audition);
        menu.addItem(2,"Move to playhead",editable);
        menu.addItem(3,"Accept as hot cue",editable);
        menu.addItem(4,"Dismiss suggestion",editable);
        menu.showMenuAsync(PopupMenu::Options().withTargetComponent(hot[slot]),
            [safe=SafePointer<Deck>(this),slot,cue,loaded=track](int item){
                if(!safe||safe->track!=loaded||safe->wave.hotCues[slot]||safe->suggestions[slot]!=cue)return;
                if(item==1)safe->auditionSuggestion(cue["timeSec"]);
                if(item==2&&safe->onEditSuggestion){
                    const double time=safe->currentPosition();
                    if(time>=0.&&time<safe->wave.duration){
                        auto moved=cue.clone();
                        moved.getDynamicObject()->setProperty("timeSec",time);
                        safe->onEditSuggestion(slot,moved);
                    }
                }
                if(item==3&&safe->onAcceptSuggestion&&safe->onAcceptSuggestion(slot,cue)&&safe->onEditSuggestion)
                    safe->onEditSuggestion(slot,{});
                if(item==4&&safe->onEditSuggestion)safe->onEditSuggestion(slot,{});
            });
    }
    var hotRecord(size_t i)const{return wave.hotCues[i]?cueRecord(*wave.hotCues[i],hotLabels[i],cueColorRecord(hotColors[i]),hotLoopEnds[i]?var(*hotLoopEnds[i]):var{}):var{};}
    void applyHotSlot(size_t i,const var& cueData){wave.hotCues[i].reset();hotLoopEnds[i].reset();hotLabels[i].clear();
        if(cueData.isObject()){wave.hotCues[i]=static_cast<double>(cueData["timeSec"]);hotLabels[i]=cueData["comment"].toString();if(!cueData["loopTimeSec"].isVoid())hotLoopEnds[i]=static_cast<double>(cueData["loopTimeSec"]);hotColors[i]=cueColor(cueData["color"]);}
        hot[i].setTooltip((hotLabels[i].isEmpty()?String{}:hotLabels[i]+" | ")+"Set or trigger; Ctrl replaces, Shift deletes");overview.hotCues=wave.hotCues;refreshHot();
    }
    void applyHotBank(const var& bank){wave.hotCues={};hotLoopEnds={};hotLabels={};
        hotColors=defaultHotColors();
        for(auto& h:hot)h.setTooltip("Set or trigger cue; Ctrl replaces at playhead; Shift deletes");
        const auto slots=preparedHotSlots(bank);
        for(size_t i=0;i<slots.size();++i)if(slots[i])applyHotSlot(i,*slots[i]);
        overview.hotCues=wave.hotCues;refreshHot();
    }
    void activateHot(size_t i,bool replace=false,bool erase=false){if(!track||i>=8)return;
        if(erase||!wave.hotCues[i]||replace){var cueData;if(!erase){const auto color=hotColors[i];cueData=syzygy::object({{"timeSec",jlimit(0.,wave.duration,quantize.getToggleState()?nearest(currentPosition()):currentPosition())},{"comment",hotLabels[i]},{"color",syzygy::object({{"r",static_cast<int>(color.getRed())},{"g",static_cast<int>(color.getGreen())},{"b",static_cast<int>(color.getBlue())}})}});}
            if(onHotEdit&&onHotEdit(i,cueData))return;applyHotSlot(i,cueData);return;}
        if(onHotTrigger&&onHotTrigger(i))return;
        if(!engineReady){transport(*wave.hotCues[i],true,true);return;}
        if(hotLoopEnds[i]){wave.loopStart=*wave.hotCues[i];wave.loopEnd=*hotLoopEnds[i];if(grid.value.bpm>0)loopBeats=grid.value.beatAt(wave.loopEnd)-grid.value.beatAt(wave.loopStart);wave.loopActive=true;sendLoop();}else if(wave.loopActive){wave.loopActive=false;sendLoop();}
        transport(*wave.hotCues[i],true,true);
    }
    void nudge(int direction,bool down,bool fine=false){if(gridOpen){if(down){grid.remember();const auto delta=direction*(fine?.0001:.001);grid.value.origin+=delta;for(auto& b:grid.value.beats)b+=delta;grid.notify();}return;}if(loopAdjust&&down){adjustBoundary((loopAdjust==1?wave.loopStart:wave.loopEnd)+direction*(fine?.0001:.001));return;}if(down){if(track&&engineReady)jog.nudge(direction,Time::getMillisecondCounterHiRes(),fine);}else if(!wave.gesturing)jog.releaseNudge(direction,Time::getMillisecondCounterHiRes());}
    void beatJumpBy(double beats){
        if(!track||grid.value.bpm<=0)return;
        if(onBeatJump){onBeatJump(beats);return;}
        seek(grid.value.timeAt(grid.value.beatAt(currentPosition())+beats),false);
    }
    void beatJump(int direction){
        const auto index=jumpSize.getSelectedItemIndex();
        if(juce::isPositiveAndBelow(index,static_cast<int>(syzygy::beatJumpSizes.size())))
            beatJumpBy(direction*syzygy::beatJumpSizes[static_cast<size_t>(index)].beats);
    }
    void toggleLoopAdjustment(int boundary){
        loopAdjust=loopAdjust==boundary?0:boundary;
        if(loopAdjust&&jog.external())jog.end(Time::getMillisecondCounterHiRes(),true);
        refreshLoopButtons();
    }
    void manualIn(){if(!track)return;if(wave.loopActive){toggleLoopAdjustment(1);return;}const auto point=quantize.getToggleState()?nearest(currentPosition()):currentPosition();if(!editCuePoint(point))return;wave.loopInMark=overview.loopInMark=jlimit(0.,wave.duration,point);sendLoop("marker");}
    void manualOut(){if(!track)return;if(wave.loopActive){toggleLoopAdjustment(2);return;}const auto pos=currentPosition();const auto start=wave.loopInMark.value_or(cuePoint<pos-.05?cuePoint:-1);if(start<0)return;auto end=quantize.getToggleState()?nearest(pos):pos;if(end<=start&&grid.value.bpm>0)end=grid.value.timeAt(grid.value.beatAt(start)+1);if(end<=start||end>wave.duration)return;
        wave.loopStart=start;wave.loopEnd=end;wave.loopActive=true;loopBeats=grid.value.bpm>0?grid.value.beatAt(end)-grid.value.beatAt(start):0;wave.loopInMark.reset();overview.loopInMark.reset();sendLoop("manual");}
    void adjustBoundary(double value){if(!wave.loopActive)return;const auto gap=std::min(.005,(wave.loopEnd-wave.loopStart)*.5);if(loopAdjust==1)wave.loopStart=jlimit(0.,wave.loopEnd-gap,value);else if(loopAdjust==2)wave.loopEnd=jlimit(wave.loopStart+gap,wave.duration,value);if(grid.value.bpm>0)loopBeats=grid.value.beatAt(wave.loopEnd)-grid.value.beatAt(wave.loopStart);sendLoop("adjust");}
    void refreshLoopButtons(){loop.setButtonText(wave.loopActive?"EXIT":"RELOOP");
        loop.setEnabled(track&&(hasLoop||wave.loopActive));
        loopA.setButtonText(wave.loopActive?"1/2":"4 BEAT");
        loopA.setEnabled(track&&grid.value.bpm>0);
        loopB.setEnabled(track&&grid.value.bpm>0&&wave.loopActive);
        loopA.setTooltip("Start a four-beat loop, or halve the active loop");
        loopB.setTooltip("Double the active loop");
        loop.setTooltip("Exit the active loop or re-enter the last loop");
        autoLoop.setEnabled(track&&grid.value.bpm>0);
        autoLoop.setToggleState(wave.loopActive,dontSendNotification);
        const auto found=std::find_if(syzygy::beatLoopSizes.begin(),syzygy::beatLoopSizes.end(),
            [this](const auto& size){return std::abs(loopBeats-size.beats)<1e-8;});
        const auto label=found==syzygy::beatLoopSizes.end()
            ?(loopBeats>0?String(loopBeats,2):String{}) : String(found->label);
        loopSize.setButtonText(label.isEmpty()?"BEATS":label+(loopBeats==1?" BEAT":" BEATS"));
        loopSize.setEnabled(track&&grid.value.bpm>0);}
    void reloop(){if(wave.loopActive){wave.loopActive=false;loopAdjust=0;sendLoop("exit");}else if(hasLoop&&wave.loopEnd>wave.loopStart){wave.loopActive=true;sendLoop("reloop");}}
    void toggleLoop(){
        if(!track)return;
        if(wave.loopActive){wave.loopActive=false;loopAdjust=0;sendLoop("exit");}
        else startBeatLoop(loopBeats>0?loopBeats:4.);
    }
    double beatLoopStartAt(double position,double beats,bool fixed)const{
        if(quantize.getToggleState()){
            if(!fixed)position=nearest(position);
            else{
                const auto beat=grid.value.beatAt(position);
                const auto aligned=beats>=1.?std::floor(beat+.5):std::floor(beat/beats+1e-9)*beats;
                position=grid.value.timeAt(aligned);
            }
        }
        return jlimit(0.,wave.duration,position);
    }
    void startBeatLoop(double beats,bool fixed=false){
        if(!track||grid.value.bpm<=0)return;
        const double start=beatLoopStartAt(currentPosition(),beats,fixed);
        const auto end=loopEndAt(start,beats);
        if(!end){if(onLoopTooLong)onLoopTooLong();return;}
        loopAdjust=0;
        loopBeats=beats;
        wave.loopStart=start;
        wave.loopEnd=*end;
        wave.loopActive=true;
        wave.loopInMark.reset();
        sendLoop(fixed?"beat":"auto");
    }
    void chooseBeatLoop(double beats){
        if(wave.loopActive)resizeBeatLoop(beats);
        else startBeatLoop(beats,true);
    }
    std::function<void(int)> loopSizeMenuCallback(){
        return [safe=Component::SafePointer<Deck>(this),openedGeneration=generation,
                openedTrack=std::weak_ptr<Track>(track)](int choice){
            if(!safe||choice<=0||static_cast<size_t>(choice)>syzygy::beatLoopSizes.size())return;
            // The deck can receive a replacement while the popup is open.
            if(!safe->track||safe->generation!=openedGeneration||safe->track!=openedTrack.lock())return;
            safe->chooseBeatLoop(syzygy::beatLoopSizes[static_cast<size_t>(choice-1)].beats);
        };
    }
    void dedicatedBeatLoop(bool longer){
        if(wave.loopActive){
            const auto beats=jlimit(.125,64.,loopBeats*(longer?2.:.5));
            if((longer&&beats>loopBeats)||(!longer&&beats<loopBeats))resizeBeatLoop(beats);
        }else startBeatLoop(longer?8.:4.,true);
    }
    double currentPosition()const{return positionNow?positionNow():wave.position;}
    double nearest(double pos)const{
        if(!(grid.value.bpm>0))return pos;
        const auto unit=quantization().beats();
        if(grid.value.variable&&grid.value.beats.size()>1)return grid.value.nearestMeasured(pos,unit,wave.duration).value_or(pos);
        return grid.value.timeAt(std::floor(grid.value.beatAt(pos)/unit+.5)*unit);
    }
    void seek(double value,bool timed=true){
        value=jlimit(0.0,wave.duration,value);
        if(startupPending){transport(value,false,true);setPosition(value);return;}
        if(onTransport&&(playing||queuedStart||(sharedTransportActive&&sharedTransportActive()))){
            if(timed&&onSeek)onSeek(value);
            else transport(value,playing,true);
            return;
        }
       #if defined(SYZYGY_SOURCE_ONLY)
        // Tell the render graph where to prefetch before PLAY resumes.
        if(engineReady&&onTransport&&track
           &&syzygy::DeckPcmCache::streams(static_cast<size_t>(track->frames),track->channels)
           &&transport(value,false,true))return;
       #endif
        setPosition(value);
    }
    bool transport(double pos,bool run,bool jump){if(!track)return false;transportStateHandled=false;if(onTransport&&!onTransport(pos,run,jump))return false;if(!transportStateHandled&&!(sharedTransportActive&&sharedTransportActive()))applyTransportState(pos,run);return true;}
    void setQueuedStart(bool queued){queuedStart=queued;unload.setEnabled(!playing&&!queued);play.setButtonText(startupPending?"STARTING":queued?"QUEUED":playing?"PAUSE":"PLAY");}
    void applyTransportState(double pos,bool run){playing=run;setQueuedStart(false);setPosition(pos);}
    void setPosition(double pos){
        const auto next=jlimit(0.,wave.duration,pos);
        if(std::abs(wave.position-next)<.00001)return;
        wave.setPosition(next);
        overview.setPosition(next);
        refreshTrackTime();
        refreshCueCountdown();
    }
    static String clockText(int64 seconds){
        return String(seconds/60)+":"+String(seconds%60).paddedLeft('0',2);
    }
    static int64 clockSeconds(double seconds){
        return std::isfinite(seconds)?static_cast<int64>(std::ceil(jlimit(0.,2147483647.,seconds))):0;
    }
    void refreshTrackTime(){
        const auto duration=track?clockSeconds(track->duration):-1;
        const auto remaining=track?clockSeconds(track->duration-wave.position):-1;
        if(duration==displayedDuration&&remaining==displayedRemaining)return;
        displayedDuration=duration;
        displayedRemaining=remaining;
        trackTime.setText(track?"-"+clockText(remaining)+" / "+clockText(duration):String{},dontSendNotification);
    }
    void refreshCueCountdown(){
        String text;
        if(track&&cueGridUsable&&playbackRate>=0.){
            auto visible=wave.hotCues;
            for(size_t i=0;i<suggestions.size();++i)
                if(!visible[i])visible[i]=wave.suggestionTimes[i];
            const auto next=syzygy::nextHotCue(grid.value,visible,wave.position,wave.duration,
                                               wave.loopActive,wave.loopStart,wave.loopEnd);
            if(next){
                const bool bars=next->beats>=4.-1e-8;
                const auto units=std::max(1.,std::ceil(next->beats/(bars?4.:1.)-1e-8));
                const auto letter=String::charToString(static_cast<juce_wchar>('A'+next->slot));
                const auto name=wave.hotCues[next->slot]?hotLabels[next->slot]:wave.suggestionLabels[next->slot];
                text=String(units,0)+(bars?(units==1.?" bar":" bars"):(units==1.?" beat":" beats"))
                     +" to "+(name.isEmpty()?"Hot Cue "+letter:letter+" · "+name);
            }
        }
        if(cueCountdown.getText()==text)return;
        cueCountdown.setText(text,dontSendNotification);
        cueCountdown.setTooltip(text);
        const bool visible=text.isNotEmpty();
        if(cueCountdown.isVisible()!=visible){
            cueCountdown.setVisible(visible);
            resized();
        }
    }
    void refreshTrackDetails(){
        const double bpm=track?grid.value.bpm*nominalRate:0.;
        trackTempo.setText(track?(bpm>0?String(bpm,2)+" BPM":"-- BPM"):String{},dontSendNotification);
        trackTempo.setTooltip(track&&track->overviewOnly&&bpm<=0?"Long track overview. Set a beatgrid to use 4 BEAT.":"Deck tempo");
        const auto originalKey=track?track->key:String{};
        const auto key=syzygy::HarmonicKey::parse(originalKey);
        trackKey.setText(key?key.label():(track?"--":""),dontSendNotification);
        trackKey.setTooltip(originalKey.isNotEmpty()?originalKey:"Track key unavailable");
        const auto colour=key.colour(this);
        trackKey.setColour(Label::textColourId,colour);
        trackKey.setColour(Label::backgroundColourId,track?colour.withAlpha(.17f):Colours::transparentBlack);
        trackKey.setColour(Label::outlineColourId,track?colour.withAlpha(.55f):Colours::transparentBlack);
        refreshTrackTime();
        refreshCueCountdown();
        if(harmonicKey!=key){
            harmonicKey=key;
            if(onHarmonicKeyChange)onHarmonicKeyChange();
        }
    }
    void refreshMetadata(){refreshTrackDetails();if(!track)return;const auto bpm=grid.value.bpm;const bool edited=std::abs(bpm-track->grid.bpm)>1e-7||std::abs(grid.value.origin-track->grid.origin)>1e-7;
        metadata.setText((loadError.isEmpty()?String{}:"Load failed | previous shared track restored | ")+String(track->fromSharedAnalysis?"SHARED ":String{})+(track->prepared?"REKORDBOX":"NATIVE")+String(edited?" + LOCAL GRID | ":" | ")+clockText(clockSeconds(track->duration))+" | "+
            (bpm>0?String(bpm,3)+" -> "+String(bpm*nominalRate,2)+" BPM":"Grid unavailable")+" | "+track->key,dontSendNotification);}
    void refreshHot(){
        using R=syzygy::ThemeRole;
        for(size_t i=0;i<hot.size();++i){
            const bool proposed=i<suggestions.size()&&!wave.hotCues[i]&&suggestions[i].isObject();
            const auto suggestion=proposed?suggestions[i]:var{};
            wave.suggestionTimes[i]=proposed?std::optional<double>{static_cast<double>(suggestion["timeSec"])}:std::nullopt;
            wave.suggestionLabels[i]=suggestion["comment"].toString();
            const auto letter=String::charToString(static_cast<juce_wchar>('A'+i));
            hot[i].setButtonText(proposed?letter+" "+wave.suggestionLabels[i]:letter);
            if(proposed)hot[i].setTooltip(letter+" · "+wave.suggestionLabels[i]+" · Auto Cue suggestion. Click for actions.");
            else hot[i].setTooltip((hotLabels[i].isEmpty()?String{}:hotLabels[i]+" | ")+"Set or trigger; Ctrl replaces, Shift deletes");
            const auto hue=proposed?cueColor(suggestion["color"]):syzygy::themedCueColour(*this,i,hotColors[i]);
            const auto face=wave.hotCues[i]?hue.darker(.35f):syzygy::themeColour(*this,R::control);
            hot[i].setColour(TextButton::buttonColourId,face);
            hot[i].setColour(TextButton::textColourOffId,wave.hotCues[i]?face.contrasting():proposed?hue:syzygy::themeColour(*this,R::text));
            wave.hotColors[i]=hue.getARGB();
        }
        overview.hotColors=wave.hotColors;
        overview.suggestionTimes=wave.suggestionTimes;
        overview.suggestionLabels=wave.suggestionLabels;
        refreshCueCountdown();
        wave.repaint();
        overview.repaint();
    }
    std::optional<double> loopEndAt(double start,double beats)const{
        if(grid.value.bpm<=0||!std::isfinite(start)||!std::isfinite(beats)||beats<=0)return {};
        const double end=grid.value.timeAt(grid.value.beatAt(start)+beats);
        if(!std::isfinite(end)||end<=start||end>wave.duration+1e-8)return {};
        return std::min(end,wave.duration);
    }
    void resizeBeatLoop(double beats){
        if(!std::isfinite(beats)||beats<=0||std::abs(loopBeats-beats)<=1e-8)return;
        if(wave.loopActive||hasLoop){
            const auto end=loopEndAt(wave.loopStart,beats);
            if(!end){if(onLoopTooLong)onLoopTooLong();return;}
            wave.loopEnd=*end;
        }
        loopBeats=beats;
        sendLoop("resize");
    }
    void resizeLoop(double factor){
        if(!std::isfinite(factor)||factor<=0||loopBeats<=0)return;
        const auto requested=jlimit(1.0/32,512.0,loopBeats*factor);
        // A manual loop can fall outside the preset range. Do not resize
        // against the direction requested by a button or the MIDI encoder.
        if((factor<1&&requested<loopBeats)||(factor>1&&requested>loopBeats))
            resizeBeatLoop(requested);
    }
    var loopRecord()const{return syzygy::object({{"active",wave.loopActive},{"hasLoop",hasLoop||wave.loopActive},{"start",hasLoop||wave.loopActive?wave.loopStart:0.},{"end",hasLoop||wave.loopActive?wave.loopEnd:0.},{"beats",loopBeats>0?loopBeats:4.},{"pending",wave.loopInMark?var(*wave.loopInMark):var{}}});}
    void applyLoopState(const var& state){if(!syzygy::validLoopState(state))return;wave.loopActive=state["active"];hasLoop=state["hasLoop"];wave.loopStart=state["start"];wave.loopEnd=state["end"];loopBeats=state["beats"];if(!wave.loopActive)loopAdjust=0;
        wave.loopInMark=state["pending"].isVoid()?std::nullopt:std::optional<double>{static_cast<double>(state["pending"])};overview.loopInMark=wave.loopInMark;overview.loopStart=wave.loopStart;overview.loopEnd=wave.loopEnd;overview.loopActive=wave.loopActive;refreshLoopButtons();refreshCueCountdown();wave.repaint();overview.repaint();}
    void sendLoop(String kind="edit"){if(wave.loopActive)hasLoop=true;else loopAdjust=0;refreshLoopButtons();overview.loopStart=wave.loopStart;overview.loopEnd=wave.loopEnd;overview.loopActive=wave.loopActive;overview.loopInMark=wave.loopInMark;refreshCueCountdown();wave.repaint();overview.repaint();if(onLoop)onLoop(kind);}
    void clearTrackLoop(){
        hasLoop=false;
        loopAdjust=0;
        for(auto* display:{&wave,&overview}){
            display->loopActive=false;
            display->loopStart=display->loopEnd=0.;
            display->loopInMark.reset();
        }
    }
    void show(std::shared_ptr<Track> value){cancelAutoCueJob();suggestions={};pendingAnalysis.reset();analysisInFlight=false;analysisError.clear();showTransferRetry(false);loadError.clear();loadSource=File{};wave.status.clear();wave.endGesture();jog.end(Time::getMillisecondCounterHiRes(),true);track=std::move(value);playing=false;cueHeld=cueWasPlaying=false;applyCuePoint(track->grid.origin>=0&&track->grid.origin<track->duration?track->grid.origin:0.);clearTrackLoop();refreshLoopButtons();unload.setEnabled(true);
        grid.setEnabled(true);
        title.setText(track->title.isEmpty()?track->source.getFileName():track->title+(track->artist.isEmpty()?"":"  |  "+track->artist),dontSendNotification);
        metadata.setTooltip({});
        wave.setWaveData(track->bands,track->rgb,track->duration);overview.setWaveData(track->bands,track->rgb,track->duration);
        settingGrid=true;grid.setGrid(track->grid);settingGrid=false;applyHotBank(track->hotCues);
        overview.hotCues=wave.hotCues;refreshHot();setPosition(0);refreshMetadata();resized();repaint();
    }
    bool isInterestedInFileDrag(const StringArray&)override{return true;}
    void filesDropped(const StringArray& files,int,int)override{if(!files.isEmpty()&&onLoad)onLoad(File(files[0]));}
    bool isInterestedInDragSource(const SourceDetails& details)override{return syzygy::isUsbTrackDrag(details.description);}
    void itemDragEnter(const SourceDetails& details)override{trackDragOver=true;draggedTitle=details.description["title"].toString();repaint();}
    void itemDragExit(const SourceDetails&)override{trackDragOver=false;draggedTitle.clear();repaint();}
    void itemDropped(const SourceDetails& details)override{
        itemDragExit(details);
        if(isInterestedInDragSource(details)&&onUsbDrop)onUsbDrop(File(details.description["root"].toString()),static_cast<int>(details.description["trackId"]),details.description["contentId"].toString());
    }
    void paintOverChildren(Graphics& g)override{if(!trackDragOver)return;
        const auto color=playing||queuedStart?Colour(0xffffb64a):Colour(0xff5ddcc8);
        g.setColour(color.withAlpha(.08f));g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(2),5);
        g.setColour(color);g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(2),5,2);
        auto box=getLocalBounds().reduced(14).withHeight(42);g.setColour(syzygy::themeColour(*this,syzygy::ThemeRole::raised).withAlpha(.94f));g.fillRoundedRectangle(box.toFloat(),4);
        const String caption=queuedStart?"Cancel queued playback before loading":
            playing?"Pause this deck before loading":"Release to load: "+draggedTitle;
        g.setColour(color);g.drawFittedText(caption,box.reduced(8),Justification::centredLeft,1);
    }
    void paint(Graphics& g)override{
        const auto bounds=getLocalBounds().toFloat();
        g.setColour(syzygy::themeColour(*this,syzygy::ThemeRole::panel));g.fillRect(bounds);
    }
    void showTransferRetry(bool visible) {
        if (retryTransfer.isVisible()==visible) return;
        retryTransfer.setVisible(visible);
        resized();
    }
    using ControlGroup=std::initializer_list<std::pair<Component*,int>>;
    static void placeControls(juce::Rectangle<int> row,ControlGroup controls,int gap) {
        int weight=0;
        for(const auto& entry:controls)weight+=entry.second;
        const int pixels=jmax(0,row.getWidth()-gap*(static_cast<int>(controls.size())-1));
        int used=0;
        for(const auto& [control,share]:controls){
            const int width=pixels*(used+share)/weight-pixels*used/weight;
            control->setBounds(row.removeFromLeft(width));
            row.removeFromLeft(gap);
            used+=share;
        }
    }
    void resized()override{
        const bool compact=getHeight()<320,tight=getHeight()<250;
        auto r=getLocalBounds().reduced(8,tight?4:8);
        auto header=r.removeFromTop(tight?22:29);
        badge.setBounds(header.removeFromLeft(24));
        const bool narrowHeader=header.getWidth()<460;
        masterButton.setBounds(header.removeFromRight(narrowHeader?49:63).reduced(1));
        syncButton.setBounds(header.removeFromRight(narrowHeader?42:55).reduced(1));
        trackKey.setBounds(header.removeFromRight(37).reduced(2,2));
        trackTempo.setBounds(header.removeFromRight(narrowHeader?56:66).reduced(1));
        trackTime.setBounds(header.removeFromRight(narrowHeader?90:104).reduced(1));
        title.setBounds(header.reduced(3,0));
        using View=syzygy::BoothViewPreferences;
        const bool showMetadata=viewPreferences.shows(View::metadata);
        const bool hasSuggestions=std::any_of(wave.suggestionTimes.begin(),wave.suggestionTimes.end(),
                                             [](const auto& point){return point.has_value();});
        const bool showPads=viewPreferences.shows(View::pads)||hasSuggestions;
        const bool showTransport=viewPreferences.shows(View::transport);
        metadata.setVisible(showMetadata);
        deckPanel.setVisible(showPads);
        for(auto* button:{&play,&cueButton,&loopA,&loopB,&loop,&edit})button->setVisible(showTransport);
        auto statusRow=r.removeFromTop(showMetadata||retryTransfer.isVisible()||cueCountdown.isVisible()||track?(compact?19:23):0);
        autoCues.setVisible(track!=nullptr);
        if(track)autoCues.setBounds(statusRow.removeFromLeft(82).reduced(0,1));
        if (retryTransfer.isVisible()) {
            retryTransfer.setBounds(statusRow.removeFromRight(jmin(126,statusRow.getWidth())).reduced(0,1));
            statusRow.removeFromRight(4);
        }
        if(cueCountdown.isVisible()){
            const int width=showMetadata?jmin(238,statusRow.getWidth()/2):statusRow.getWidth();
            cueCountdown.setBounds(statusRow.removeFromRight(width));
        }
        metadata.setBounds(statusRow);
        auto panel=r.removeFromBottom(showPads?(tight?28:33):0);
        deckPanel.setBounds(panel.removeFromLeft(panel.getWidth()>400?105:91));
        panel.removeFromLeft(8);
        if(showPads)r.removeFromBottom(tight?2:4);
        auto transportRow=r.removeFromBottom(showTransport?(tight?32:38):0);
        placeControls(transportRow,{{&play,6},{&cueButton,5},{&loopA,5},{&loopB,4},{&loop,6},{&edit,5}},3);
        if(showTransport)r.removeFromBottom(tight?1:3);
        const int view=showPads?deckPanel.getSelectedId():0;
        for(auto& pad:hot){pad.setVisible(view==1);if(view!=1)pad.setBounds({});}
        const auto placePanel=[&](int id,ControlGroup group){
            for(const auto& entry:group){
                entry.first->setVisible(view==id);
                if(view!=id)entry.first->setBounds({});
            }
            if(view==id)placeControls(panel,group,4);
        };
        placePanel(2,{{&autoLoop,7},{&loopSize,7},{&loopHalf,3},{&loopTwice,3}});
        placePanel(3,{{&jumpBack,4},{&jumpSize,6},{&jumpForward,4}});
        placePanel(4,{{&vinyl,5},{&quantize,3},{&quantizeDivision,7},{&unload,5}});
        if(view==1)placeControls(panel,{{&hot[0],1},{&hot[1],1},{&hot[2],1},{&hot[3],1},
                                       {&hot[4],1},{&hot[5],1},{&hot[6],1},{&hot[7],1}},4);
        if(gridOpen)grid.setBounds(r.removeFromBottom(53));
        const int overviewHeight=tight?20:24;
        const bool stacked=wave.getParentComponent()!=this;
        overview.showOverviewHint=stacked;
        auto overviewRow=stacked?r:viewPreferences.shows(View::overviewOnTop)?
            r.removeFromTop(overviewHeight):r.removeFromBottom(overviewHeight);
        for(auto* control:std::initializer_list<Component*>{&zoomLabel,&zoomIn,&zoomOut}){
            control->setVisible(viewPreferences.zoomButtons);
            if(!viewPreferences.zoomButtons)control->setBounds({});
        }
        if(viewPreferences.zoomButtons){
            auto zoom=overviewRow.removeFromRight(82).removeFromTop(overviewHeight);
            zoomLabel.setBounds(zoom.removeFromLeft(34));
            zoomOut.setBounds(zoom.removeFromLeft(24).reduced(1));
            zoomIn.setBounds(zoom.reduced(1));
        }
        overview.setBounds(overviewRow.reduced(0,2));
        if(!stacked)wave.setBounds(r.reduced(0,tight?1:2));
    }
};
struct Job : ThreadPoolJob {
    std::function<void()> task;
    explicit Job(std::function<void()> f):ThreadPoolJob("OpenBooth native background job"),task(std::move(f)){}
    JobStatus runJob() override { task(); return jobHasFinished; }
};
struct CallbackTimer : Timer {std::function<void()> action;void timerCallback()override{if(action)action();}};
juce::Rectangle<int> fittedWindowBounds(juce::Rectangle<int> workArea,BorderSize<int> frame,Point<int> preferredSize){
    const auto available=frame.subtractedFrom(workArea);
    return available.withSizeKeepingCentre(jmin(preferredSize.x,available.getWidth()),
                                          jmin(preferredSize.y,available.getHeight()));
}
BorderSize<int> windowFrame(Component& window){
    if(auto* peer=window.getPeer())if(const auto frame=peer->getFrameSizeIfPresent())return *frame;
    return {32,8,8,8};
}
class Booth : public Component, public DragAndDropContainer, private Timer {
public:
    Skin skin;
    TextButton settingsButton{"Settings"};
    std::unique_ptr<syzygy::AppearanceWindow> appearanceWindow;
    syzygy::BoothAppearance appearance;
    std::unique_ptr<FileChooser> themeChooser;
    CallbackTimer appearanceSaveTimer;
    std::unique_ptr<syzygy::ProgrammeOutputWindow> programmeWindow;
    syzygy::WavePaintStats wavePaints;
    std::unique_ptr<syzygy::PerformanceWindow> performanceWindow;
    bool reduceMovingWaveformDetail=false;
    void showPerformance();juce::var performanceReport();
    void restoreWaveformPreferences();void setReducedMotionWaveforms(bool);
    Label roomState;
    std::unique_ptr<syzygy::RoomWindow> roomWindow;
    String roomPeer;
    void showRoom();void refreshRoom();
    syzygy::MappingOverlay midiPicker;
    syzygy::RemoteCursors remoteCursors{*this,[this]{return shared.get();},[this]() -> const std::vector<syzygy::MappingOverlay::Entry>& {return midiPicker.entries;}};
    std::unique_ptr<DocumentWindow> midiWindow;
    syzygy::MidiPanel* midiPanel=nullptr;
    std::array<double,4> loopEncoderRemainder{};
    std::array<double,4> jumpEncoderRemainder{};
    std::array<bool,4> midiJogTouch{};
    syzygy::BeatFx fx;
    TextButton fxButton{"FX"};
    bool fxOpen=false;
    double lastFxBpm=0;
    struct FxGridAnchor {
        juce::int64 nativeAt;
        double phase,beatsPerSecond;
        double phaseAt(juce::int64 now) const {return phase+(now-nativeAt)*1e-9*beatsPerSecond;}
    };
    std::optional<FxGridAnchor> lastFxGrid;
    std::map<String,double> fxParameters,roomFxAtStart;
    var fxGridObservation;
    int lastFxSource=0;
    bool lastFxAutomatic=true,fxGridSent=false;
    std::array<Deck,4> decks;
    std::array<syzygy::MixerChannel,4> channels;
    syzygy::CrossfaderControls crossfader;
    std::optional<syzygy::CrossfaderGains> sentCrossfader;
    std::array<syzygy::TempoSlider,4> rate;
    std::array<TextButton,4> tempoRange,tempoReset;
    std::array<ToggleButton,4> mt;
    syzygy::LocalSyncTimeline soloTimeline;
    std::array<bool,4> soloSyncOn{};
    std::array<double,4> soloProjectedAt{};
    int soloMaster=0;
    std::array<bool,4> soloImported{};
    std::array<double,4> soloImportAfter{};
    std::array<std::vector<std::pair<double,var>>,4> soloLoopStages;
    struct SoloDeferredFollow{syzygy::SyncCarryResult result;size_t source=0;std::string sourceLoad;double wanted=1;};
    std::array<std::optional<SoloDeferredFollow>,4> soloDeferredFollow;
    bool leaveShared();bool enterRoom(const var&);
    bool roomEntryAllowed();
    bool beginRoomSession(const var&);
    var roomPanelStatus()const;
    std::shared_ptr<std::atomic_bool> roomEntryPreparation;
    bool cancelRoomEntry(){
        if(!roomEntryPreparation)return false;
        roomEntryPreparation->store(true);
        roomEntryPreparation.reset();
        return true;
    }
    syzygy::SyncPolicy soloSyncState();
    std::optional<double> quantizedPlacementAt(const syzygy::SyncPolicy&,syzygy::LaunchQuantization)const;
    bool applySoloManual(size_t,const syzygy::SyncPlacement&,const var& geometry={});
    bool triggerSoloHot(size_t,size_t);
    bool seekDeck(size_t,double);
    bool jumpDeck(size_t,double);
    bool setDeckSync(size_t,bool);bool setTempoMaster(size_t);
    bool applySoloSync(size_t,const std::vector<syzygy::SyncPlacement>&);
    void followSoloTempo(size_t,const syzygy::SyncFollowChange&);
    void tickSoloSync();void refreshSyncControls();
    void adoptSoloJogAnchor(const syzygy::NativeAnchorSample&);
    void cancelSoloSyncForJog(size_t);
    ComboBox outputDevice,routing;
    syzygy::AudioPreferences audioPreferences;
    StringArray outputNames;
    String audioOutputFailure;
    bool outputChoiceAvailable=true;
    TextButton refreshDevice{"SCAN"};
    Slider master,phonesLevel,phonesMix;
    Label masterLabel,phonesLabel,mixLabel;
    syzygy::LevelMeter masterMeter;
    syzygy::MeterEnvelope masterInputSignal;
    std::array<std::shared_ptr<std::atomic_bool>,4> cancelled;
    TextButton render{"Export 8s deck preview"},recordButton{"REC"};
    std::unique_ptr<syzygy::RecordingWindow> recordingWindow;
    std::unique_ptr<FileChooser> recordingFolderChooser;
    std::unique_ptr<FileChooser> recordingRecoveryChooser;
    ThreadPool recordingJobs{1};
    bool recording=false,recordOpening=false,recordFinalizing=false,recordStopRequested=false,recordingSourceInterrupted=false;
    bool recordRecovering=false;
    File recordingFile;
    File recordingFolder=syzygy::readRecordingFolder();
    bool recordingResultFileAvailable=false;
    double recordingRate=0;
    var lastRecordingReport;
    TextButton libraryButton{"LIBRARY"},audioButton{"Enable audio"},layoutButton{"4 DECKS"};
    ComboBox deckPair;
    Label audioSummary;
    ComboBox deckFocus;
    std::unique_ptr<syzygy::AudioWindow> audioWindow;
    bool scanningOutputs=false;
    syzygy::UsbBrowser library;
    std::unique_ptr<FileChooser> libraryChooser;
    CallbackTimer libraryWatch;String libraryLoadedStamp;File libraryReadSource;bool libraryStampPending=false;
    bool libraryReadPending()const{return libraryReadSource!=File{};}
    syzygy::LiveEngine engine;
    std::unique_ptr<syzygy::SharedSession> shared;
    std::function<void()> sharedChanged;
    std::function<void(String)> sharedError;
    struct SharedAsset{File source,analysis;std::shared_ptr<Track> owner;bool registered=false,received=false,loading=false,registrationFailed=false;String failure,registrationId;std::shared_ptr<std::atomic_bool> cancel;};
    struct Publication{size_t deck;uint64_t generation;String key;double at,cuePoint,position,rate;var loop;std::function<bool()> staged;};
    std::map<String,SharedAsset> sharedAssets;
    std::function<void(const var&)> observeSharedTrack;
    std::function<void(size_t,File&)> registrationSourceForTest;
    std::function<void(const var&)> receiveRequestForTest;
    bool holdRegistrationForTest=false;
    var heldRegistrationForTest;
    std::function<void(size_t,File&,std::shared_ptr<std::atomic_bool>&)> sharedPreparationForTest;
    std::shared_ptr<std::atomic_bool> heldSharedPreparationForTest;
    // Test-only lower budget for deterministic receiver admission without
    // multi-hundred-MiB fixtures. Production uses the source engine's budget.
    juce::int64 decodedAudioBudgetForTest=0;
    int sharedPreparationCallbacksForTest=0;
    std::shared_ptr<std::atomic_bool> recordingGateEnteredForTest;
    std::vector<Publication> publications;
    std::map<String,String> requestedAssets;
    std::array<String,4> desiredLoad,installedAsset,appliedTransport;
    // Receiver-side capacity hold: the room load is authoritative, but the
    // currently decoded deck stays installed until admission can pass.
    std::array<String,4> sharedAdmissionBlocked;
    std::array<Array<var>,4> submittedTransports,submittedLoops;
    std::array<String,4> loopProjection;
    String localManualIntent;
    struct PendingSharedGrid {var patch;String load;double at=0;};
    std::array<std::optional<PendingSharedGrid>,4> pendingSharedGrids;
    std::array<String,4> gridProjection;
    std::array<double,4> lastSharedGridSend{};
    std::array<uint64_t,4> sharedGridSent{};
    void publishSharedGrid(size_t,bool);void flushSharedGrid(size_t);void tickSharedGrid();void applySharedGrid(size_t,bool force=false);

    struct LocalJog {int64 token=0;double began=0,lastSent=0,hand=0;bool active=false,scratch=false,pendingRelease=false;};
    struct PausedJogPlayhead {
        double position;
        int track;
        uint64_t previousReport;
        int64 submittedNs;
        bool awaiting(const syzygy::LiveEngine::State& state,size_t deck,int expectedTrack,int64 now)const{
            if(track!=expectedTrack||now-submittedNs>=700000000)return false;
            const auto& sample=state.servoLatest[deck];
            return !(state.positionReports>previousReport&&sample.correlated&&sample.jogging&&sample.trackId==track
                     &&std::abs(sample.position-position)<.01);
        }
    };
    struct SharedJog {String load,token,stamp,owner;int track=0;bool active=false,settling=false,expired=false,scratch=false;double hand=0,lastPacket=0,minContext=0;uint64_t minAnchor=0;int64 releasedMono=0;std::optional<syzygy::NativeAnchorSample> anchor;std::optional<PausedJogPlayhead> pausedPlayhead;};
    struct JogStats {uint64_t packets=0,applied=0,landings=0,expired=0,recovered=0,checkpoints=0,ignoredAnchors=0;};
    std::array<LocalJog,4> localJog;
    std::array<SharedJog,4> sharedJog;
    std::array<JogStats,4> jogStats;
    bool sharedJogBusy(size_t i)const{return sharedTrackMode()&&(sharedJog[i].active||sharedJog[i].settling);}
    void publishSharedJog(size_t,bool,bool,double,bool);void applySharedJog(size_t);void tickSharedJog();void finishSharedJogForStop();var sharedJogDiagnostics()const;

    void publishSharedLoop(size_t,const String&);bool triggerSharedHot(size_t,size_t);
    std::array<bool,4> localPreparing{};
    std::array<double,4> localLoadAt{};
    // A shared library/USB selection is resolved in the background before any
    // deck state changes. The serial/cancel pair makes later selections and
    // unloads supersede an in-flight preflight.
    std::array<uint64_t,4> loadRequestSerial{};
    std::array<std::shared_ptr<std::atomic_bool>,4> loadPreflightCancel;
    std::function<var(const File&,int,const String&)> libraryPreflightForTest;
    std::function<void(size_t,std::shared_ptr<std::atomic_bool>&)> libraryPreflightGateForTest;
    std::shared_ptr<std::atomic_bool> heldLibraryPreflightForTest;
    std::array<uint64_t,4> deckUnloadCalls{},deckUploadCalls{},deckPublishCalls{},loadPreflightStarts{};
    void cancelLoadPreflight(size_t i){
        if(loadPreflightCancel[i]){loadPreflightCancel[i]->store(true);loadPreflightCancel[i].reset();}
        ++loadRequestSerial[i];
    }
    struct ServoRuntime{syzygy::ServoState policy;int trackId=0;double notBeforeHostNs=0;uint64_t samples=0,trims=0,snaps=0,deferred=0,ignoredReadiness=0,ignoredJog=0,ignoredLoop=0,ignoredOld=0,ignoredClock=0;double maxDriftMs=0,lastSampleAgeMs=0,reportedTrim=std::numeric_limits<double>::quiet_NaN();Array<var> sourceSnaps;};
    std::array<ServoRuntime,4> sharedServo;
    bool servoWasShared=false;
    void resetSharedServo(size_t);void tickSharedServo();var sharedServoDiagnostics()const;
    uint64_t sharedEpoch=0;
    bool sharedTracks=false,applyingShared=false;
    static String assetKey(const var&);static String loadStamp(const var&);
    std::array<String,4> cueProjection;
    std::array<uint64_t,4> cueRevision{};
    void applySharedCues(size_t);
    bool retrySharedTrack(size_t);    void publishSharedTrack(size_t);void sharedTrackEvent(const var&);void reconcileSharedDeck(size_t);void applySharedTransport(size_t,bool repair=false);void releaseUnusedSharedAssets();
    void publishStagedRoomTrack(size_t,const std::shared_ptr<Track>&,double,std::function<bool()>);
    void registerRoomTrack(const std::shared_ptr<Track>&,syzygy::Grid,Array<var>,Publication);
    void roomPublicationFailed(const Publication&,const String&);
    bool sharedTrackMode()const{return sharedTracks&&shared&&shared->active();}
    bool libraryOpen=false,singleDeck=false,pairDecks=false,audioReady=false;
    bool silentLiveCheck=false;
    bool startAudioAfterScan=false;
    int focused=0;
    uint64_t libraryGeneration=0;
    std::shared_ptr<std::atomic_bool> libraryCatalogueCancel;
    uint64_t transportCommands=0;
    double audioStarted=0;
    // Opening/buffering intent is local, not a musical event. Publish only
    // after readiness; a changed track or room plan invalidates this request.
    struct AudioPlayRequest {uint64_t generation;double position,requested;String sharedPlan;bool followRoom=false;};
    std::array<std::optional<AudioPlayRequest>,4> pendingAudioPlays;
    std::function<bool()> audioStarter; // Isolated checks inject a muted opener.
    std::function<StringArray()> outputScannerForTest;


    uint64_t audioEpoch=0;
    struct DisplayAnchor {bool valid=false;double pos=0,rate=1;juce::int64 at=0;uint64_t report=0;};
    std::array<DisplayAnchor,4> displayAnchors;
    Label status, heading;
    // Keep read-only library/device work independent of long preparation jobs.
    ThreadPool jobs{1};
    ThreadPool outputScanJobs{1};
    ThreadPool preparationJobs{1};
    ThreadPool analysisJobs{1};
    ThreadPool autoCueJobs{1};
    ThreadPool saves{1};
    enum WaveformLayout {perDeck, stackedHorizontal, stackedVertical};
    syzygy::BoothViewPreferences viewPreferences;
    Component waveformStack;
    std::array<Label,4> waveformLabels;
    int automaticDeckCount=4;
    CallbackTimer gridSaveTimer,quantizationSaveTimer;
    struct GridSave {
        File path;
        std::shared_ptr<const syzygy::Grid> grid;
        bool queued=false;
    };
    std::map<String,GridSave> pendingGridSaves;
    std::map<String,syzygy::SoloCues> sessionSoloCueEdits;
    std::array<double,4> midiGridAt{};
    std::shared_ptr<std::atomic_bool> closing=std::make_shared<std::atomic_bool>(false);
    File tempRoot = File::getSpecialLocation(File::tempDirectory).getChildFile("SyzygyNative-"+Uuid().toString());
    std::unique_ptr<FileChooser> chooser;
    std::function<void()> afterLoad;
    std::function<void(bool,File)> afterRender;
    Booth() {
        restoreWaveformPreferences();
        if constexpr(syzygy::EngineFileHost::sourceOnly){
            addAndMakeVisible(crossfader);
            crossfader.changed=[this](const String& path,double value){
                if(shared&&shared->active()){
                    if(shared->crossfaderReady())shared->control(path,value);
                }else refreshCrossfader();
            };
        }
        quantizationSaveTimer.action=[this]{quantizationSaveTimer.stopTimer();try{std::array<int,4> values;for(size_t j=0;j<4;++j)values[j]=decks[j].quantization().encode();syzygy::writeQuantizationPreferences(values);}catch(const std::exception& e){status.setText("Preferences: "+String(e.what()),dontSendNotification);}};
        const auto savedQuantization=syzygy::readQuantizationPreferences();
        tempRoot.createDirectory(); setLookAndFeel(&skin);gridSaveTimer.action=[this]{flushGridSaves();};
        for (size_t i=0;i<4;++i) {
            addAndMakeVisible(decks[i]);addAndMakeVisible(decks[i].minus);addAndMakeVisible(decks[i].plus);
            decks[i].onHarmonicKeyChange=[this]{refreshLibraryKey();};
            addAndMakeVisible(channels[i]);addAndMakeVisible(rate[i]);addAndMakeVisible(tempoRange[i]);addAndMakeVisible(tempoReset[i]);addAndMakeVisible(mt[i]);channels[i].identify(static_cast<int>(i));decks[i].badge.setText(String::charToString(static_cast<juce_wchar>('A'+i)),dontSendNotification);decks[i].badge.setColour(Label::textColourId,channels[i].name.findColour(Label::textColourId));
            decks[i].applyQuantization(savedQuantization[i]);decks[i].onQuantization=[this,i]{
                if(sharedTrackMode()&&!applyingShared)shared->control("deck"+String(static_cast<int>(i))+".quantize",decks[i].quantization().encode());
                quantizationSaveTimer.startTimer(500);
            };
            decks[i].syncButton.onClick=[this,i]{setDeckSync(i,decks[i].syncButton.getToggleState());};decks[i].masterButton.onClick=[this,i]{setTempoMaster(i);};
            channels[i].changed=[this,i](String name,double value){if(shared&&shared->active())shared->control("ch"+String(static_cast<int>(i))+"."+name,value);else if(engine.running())engine.send(syzygy::mixerParam("strip"+String(static_cast<int>(i)),name,value));};
            channels[i].cueChanged=[this]{applyMonitoring();};
            rate[i].setRange(syzygy::TempoSlider::minimumRate,2,.00001);rate[i].setValue(1,dontSendNotification);
            rate[i].setTextBoxStyle(Slider::TextBoxRight,false,65,20);rate[i].nominalBpm=[this,i]{return decks[i].grid.value.bpm;};
            rate[i].textFromValueFunction=[](double v){return String((v-1)*100,2)+"%";};rate[i].valueFromTextFunction=[](const String& text){return 1+text.getDoubleValue()/100;};
            rate[i].updateText();rate[i].setTooltip("Pitch percentage; wheel adjusts 0.1 BPM, Shift-wheel 0.01 BPM; double-click resets");rate[i].setDoubleClickReturnValue(true,1);
            tempoRange[i].setTooltip("Cycle pitch fader range");
            tempoReset[i].setButtonText("RESET");
            tempoReset[i].setTooltip("Recall the track's original tempo. Press again to restore the fader.");
            rate[i].controlsChanged=[this,i]{
                tempoRange[i].setButtonText(rate[i].rangeText());
                tempoReset[i].setToggleState(rate[i].resetActive(),dontSendNotification);
            };
            rate[i].controlsChanged();
            tempoRange[i].onClick=[this,i]{rate[i].cycleRange();};
            tempoReset[i].onClick=[this,i]{rate[i].toggleReset();};
            mt[i].setButtonText("MASTER TEMPO"); mt[i].setToggleState(true,dontSendNotification);
            decks[i].sharedTransportActive=[this]{return sharedTrackMode();};
            decks[i].canEditAutoCues=[this,i]{return canEditAutoCues(i);};
            decks[i].onGenerateAutoCues=[this,i]{generateAutoCues(i,true);};
            decks[i].onToggleAutoCues=[this,i]{applyViewCommand(60+static_cast<int>(i));};
            decks[i].onEditSuggestion=[this,i](size_t slot,const var& cue){
                if(!canEditAutoCues(i))return false;
                if(sharedTrackMode())return shared->editCue(static_cast<int>(i),8+static_cast<int>(slot),cue);
                decks[i].applySuggestion(slot,cue);
                return true;
            };
            decks[i].onAcceptSuggestion=[this,i](size_t slot,const var& cue){
                if(!canEditAutoCues(i)||decks[i].wave.hotCues[slot])return false;
                if(sharedTrackMode())return shared->editCue(static_cast<int>(i),static_cast<int>(slot),cue);
                saveSoloCue(i,slot,cue);
                return true;
            };
            decks[i].onHotEdit=[this,i](size_t slot,const var& cue){if(!sharedTrackMode()){saveSoloCue(i,slot,cue);return true;}
                const auto load=shared->timelines.load(static_cast<int>(i));
                if(!shared->clock.synced()||localPreparing[i]||desiredLoad[i]!=loadStamp(load)||installedAsset[i]!=assetKey(load)){status.setText("Wait for shared track and clock readiness before editing cues",dontSendNotification);return true;}
                if(!shared->editCue(static_cast<int>(i),static_cast<int>(slot),cue))status.setText("Shared cue edit could not be applied",dontSendNotification);return true;
            };
            decks[i].onCuePointEdit=[this,i](double point){if(!sharedTrackMode()){decks[i].applyCuePoint(point);return true;}
                const auto load=shared->timelines.load(static_cast<int>(i));
                if(!shared->clock.synced()||localPreparing[i]||desiredLoad[i]!=loadStamp(load)||installedAsset[i]!=assetKey(load)){status.setText("Wait for shared track and clock readiness before setting the cue",dontSendNotification);return false;}
                return shared->editCue(static_cast<int>(i),-1,syzygy::object({{"timeSec",point}}));
            };
            decks[i].onLoad=[this,i](File file){load(i,file);};
            decks[i].onRetryTransfer=[this,i]{retrySharedTrack(i);};
            decks[i].onUsbDrop=[this,i](File root,int id,String contentId){loadUsb(i,root,id,contentId);};
            decks[i].positionNow=[this,i]{return position(i);};
            decks[i].onJog=[this,i](bool active,bool scratch,double hand,bool deadStop){if(applyingShared){localJog[i].active=false;return;}if(sharedTrackMode()){publishSharedJog(i,active,scratch,hand,deadStop);return;}if(!audioReady||!decks[i].engineReady)return;if(active)cancelSoloSyncForJog(i);displayAnchors[i].valid=false;if(getTimerInterval()!=16)startTimerHz(60);engine.send(syzygy::object({{"t","jog"},{"deck",static_cast<int>(i)},{"active",active},{"scratch",scratch},{"hand",hand},{"deadStop",deadStop}}));};
            decks[i].onUnload=[this,i]{++deckUnloadCalls[i];cancelLoadPreflight(i);decks[i].stagingReplacement=false;decks[i].cancelActiveAnalysis();cancelAudioPlay(i);soloImported[i]=false;soloLoopStages[i].clear();if(cancelled[i])cancelled[i]->store(true);if(engine.running())engine.unload(static_cast<int>(i));if(sharedTrackMode()&&!applyingShared){shared->loadTrack(static_cast<int>(i),"",0);MessageManager::callAsync([safe=Component::SafePointer<Booth>(this),i]{if(safe){safe->reconcileSharedDeck(i);for(size_t d=0;d<4;++d)if(d!=i&&safe->sharedAdmissionBlocked[d].isNotEmpty())safe->reconcileSharedDeck(d);}});}};
            decks[i].vinyl.onClick=[this,i]{
                decks[i].jog.end(Time::getMillisecondCounterHiRes(),true);
                const bool vinyl=decks[i].vinyl.getToggleState();
                if(sharedTrackMode()){
                    shared->control("deck"+String(static_cast<int>(i))+".jogMode",vinyl?1.:0.);
                    if(shared->hasLegacyJogPeer())status.setText("Match VINYL manually on the older DJ build",dontSendNotification);
                }else if(engine.running())engine.send(syzygy::object({{"t","jogmode"},{"deck",static_cast<int>(i)},{"cdj",!vinyl}}));
            };
            decks[i].onUsb=[this,i]{
                focusDeck(static_cast<int>(i));
                library.target.setSelectedId(static_cast<int>(i+1),dontSendNotification);
                refreshLibraryKey();
                showLibrary();
            };
            decks[i].onTransport=[this,i](double pos,bool playing,bool jump){if(!audioReady||!decks[i].engineReady){
                    if(!playing||jump||decks[i].cueHeld){cancelAudioPlay(i);if(playing)status.setText("Wait for audio buffering, or press PLAY to open audio",dontSendNotification);return false;}
                    const bool followRoom=sharedTrackMode()&&(decks[i].queuedStart||
                        static_cast<bool>(shared->timelines.transportAt(static_cast<int>(i),shared->now())["playing"]));
                    pendingAudioPlays[i]=AudioPlayRequest{decks[i].generation,pos,Time::getMillisecondCounterHiRes(),audioPlayPlan(i),followRoom};
                    decks[i].setAudioPending(true);
                    if(!openAudio())cancelAudioPlay(i);else status.setText("Preparing audio - press PLAY again to cancel",dontSendNotification);
                    return false;}if(sharedTrackMode()){
                    if(!shared->clock.synced()||!engine.renderClockReady()||installedAsset[i]!=assetKey(shared->timelines.load(static_cast<int>(i)))){status.setText("Wait for shared track and clock readiness",dontSendNotification);return false;}
                    decks[i].jog.end(Time::getMillisecondCounterHiRes(),true);ScopedValueSetter<String> manual(localManualIntent,shared->peerId()+":"+String(shared->nextAuthorSequence()));if(!decks[i].playing&&playing&&!jump&&shared->startSync(static_cast<int>(i)))return true;decks[i].playbackRate=decks[i].nominalRate;if(!playing)if(const auto cancelled=shared->cancelQueued(static_cast<int>(i),pos,decks[i].playbackRate,!jump,!jump))return *cancelled;return shared->transport(static_cast<int>(i),pos,decks[i].playbackRate,playing,true,!jump,!jump);
                }
                const auto policy=soloSyncState();if(!decks[i].playing&&playing&&!jump&&soloSyncOn[i]){const auto plan=policy.align(static_cast<int>(i),true);if(!plan.empty()&&applySoloSync(i,plan)){decks[i].transportStateHandled=true;return true;}}
                decks[i].playbackRate=decks[i].nominalRate;
                if(const auto next=policy.automaticMaster(static_cast<int>(i),playing))soloMaster=*next;
                if(!soloLoopStages[i].empty()){const bool ok=applySoloManual(i,{static_cast<int>(i),engine.nowNs()*1e-6,pos,decks[i].playbackRate,playing,true,!jump,!jump});decks[i].transportStateHandled=ok;return ok;}
                decks[i].jog.end(Time::getMillisecondCounterHiRes(),true);if(playing&&getTimerInterval()!=16)startTimerHz(60);++transportCommands;
                if(static_cast<int>(i)==fx.source.getSelectedId()-1)sendFxGrid(pos);
                const auto stamp=engine.nowNs();displayAnchors[i]={true,pos,decks[i].playbackRate,stamp,engine.snapshot().positionReports};
                soloImported[i]=false;soloTimeline.schedule(static_cast<int>(i),decks[i].generation,{{static_cast<int>(i),stamp*1e-6,pos,decks[i].playbackRate,playing,true,!jump,!jump}},stamp*1e-6);soloProjectedAt[i]=stamp*1e-6;
                engine.command(syzygy::object({{"t","transport"},{"deck",static_cast<int>(i)},{"pos",pos},{"rate",decks[i].playbackRate},
                    {"playing",playing},{"immediate",true},{"seamless",!jump},{"ramp",!jump},{"at_ns",stamp}}));return true;};
            decks[i].onSeek=[this,i](double target){seekDeck(i,target);};
            decks[i].onBeatJump=[this,i](double beats){jumpDeck(i,beats);};
            decks[i].onHotTrigger=[this,i](size_t slot){return sharedTrackMode()?triggerSharedHot(i,slot):triggerSoloHot(i,slot);};
            decks[i].onLoopTooLong=[this]{status.setText("This beat loop would extend past the end of the track",dontSendNotification);};
            decks[i].onLoop=[this,i](String kind){if(sharedTrackMode()){publishSharedLoop(i,kind);return;}soloLoopStages[i].clear();if(engine.running()){const auto& w=decks[i].wave;
                engine.command(syzygy::object({{"t","loop"},{"deck",static_cast<int>(i)},{"active",w.loopActive},{"startSec",w.loopStart},{"endSec",w.loopEnd}}));}};
            decks[i].onGridLiveEdit=[this,i]{if(sharedTrackMode()){publishSharedGrid(i,false);return;}if(static_cast<int>(i)==fx.source.getSelectedId()-1)sendFxGrid();};
            decks[i].onGridEdit=[this,i]{if(sharedTrackMode()){publishSharedGrid(i,true);return;}saveGrid(i);if(static_cast<int>(i)==fx.source.getSelectedId()-1){applyFx();sendFxGrid();}};
            decks[i].onGridView=[this,i]{
                midiGridAt[i]=0;
                if(decks[i].gridOpen){
                    if(singleDeck)focusDeck(static_cast<int>(i));
                    else closeGridEditorsExcept(static_cast<int>(i));
                }
                resized();
            };
            decks[i].deckPanel.onChange=[this,i]{
                decks[i].resized();
                if(midiPicker.isVisible()){
                    midiPicker.hovered=-1;
                    midiPicker.repaint();
                    midiPicker.grabKeyboardFocus();
                }
            };
            rate[i].onValueChange=[this,i]{
                double pos=position(i);const auto before=decks[i].playbackRate,value=rate[i].getValue();
                // A shared tempo edit anchors to the musical timeline. Display
                // telemetry can trail that line and must not shift its phase.
                // A hand still owns its actual position while jogging.
                if(sharedTrackMode()&&!sharedJogBusy(i)&&!decks[i].jog.active()){
                    const auto at=shared->now();const auto current=shared->timelines.transportAt(static_cast<int>(i),at);
                    if(current.isObject())pos=static_cast<double>(current["pos"])+(static_cast<bool>(current["playing"])?std::max(0.,at-static_cast<double>(current["at"]))*.001*static_cast<double>(current["rate"]):0.);
                }
                if(sharedTrackMode()&&static_cast<double>(shared->journal.winner("deck"+String(static_cast<int>(i))+".syncOn")["value"])==1)shared->control("deck"+String(static_cast<int>(i))+".syncOn",0);
                if(!sharedTrackMode()){const auto state=soloSyncState();pos=state.decks[i].position;soloSyncOn[i]=false;}
                decks[i].playbackRate=decks[i].nominalRate=value;decks[i].refreshMetadata();
                if(decks[i].playing||(decks[i].engineReady)){const bool applied=decks[i].transport(pos,decks[i].playing,false);if(applied&&before!=value){if(sharedTrackMode())shared->followTempo(static_cast<int>(i),{shared->now(),before,value});else followSoloTempo(i,{engine.nowNs()*1e-6,before,value});}}refreshSyncControls();
            };
            mt[i].onClick=[this,i]{if(sharedTrackMode()){shared->control("deck"+String(static_cast<int>(i))+".masterTempo",mt[i].getToggleState()?1.:0.);return;}if(engine.running())engine.send(syzygy::object({{"t","mt"},{"deck",static_cast<int>(i)},{"on",mt[i].getToggleState()},{"studio",true}}));};
        }
        addChildComponent(waveformStack);
        for(auto& label:waveformLabels){
            waveformStack.addChildComponent(label);
            label.setInterceptsMouseClicks(false,false);
            label.setJustificationType(Justification::centred);
            label.setFont(FontOptions(12.f,Font::bold));
            label.setColour(Label::backgroundColourId,Colour(0xff151719));
        }
        addChildComponent(midiPicker);midiPicker.chosen=[this](String target){midiPicker.setVisible(false);showMidi();midiPanel->chooseTarget(target);};midiPicker.cancelled=[this]{midiPicker.setVisible(false);showMidi();midiPanel->cancel.onClick();};
        addAndMakeVisible(fxButton);addChildComponent(fx);fxButton.onClick=[this]{
            fxOpen=!fxOpen;fx.setVisible(fxOpen);resized();
            if(midiPicker.isVisible()){
                midiPicker.hovered=-1;
                midiPicker.repaint();
                midiPicker.grabKeyboardFocus();
            }
        };
        fx.changed=[this]{if(sharedTrackMode())publishSharedFx();else applyFx();};
        fx.color.changed=[this]{if(sharedTrackMode())publishSoundColorFx();else applySoundColorFx();};
        addAndMakeVisible(heading);heading.setText("OpenBooth",dontSendNotification);
        heading.setFont(FontOptions(19.f,Font::bold));heading.setColour(Label::textColourId,Colour(0xffeeeeee));
        heading.setBorderSize({0,9,0,0});
        addAndMakeVisible(status);status.setText("Offline Solo | Load a track and press PLAY",dontSendNotification);
        addAndMakeVisible(libraryButton);addChildComponent(audioButton);addAndMakeVisible(audioSummary);addAndMakeVisible(layoutButton);addAndMakeVisible(library);
        libraryButton.onClick=[this]{toggleLibrary();};
        libraryButton.setTooltip("Show or hide the track browser, including Open File");
        library.target.onChange=[this]{refreshLibraryKey();};
        library.fileRequested=[this]{chooseTrackFile(static_cast<size_t>(jmax(0,library.target.getSelectedItemIndex())));};
        addAndMakeVisible(settingsButton);
        settingsButton.setTooltip("Appearance, Audio, MIDI, Room, Recording, Stream and Performance");
        settingsButton.onClick=[this]{showSettingsMenu();};
        appearanceSaveTimer.action=[this]{appearanceSaveTimer.stopTimer();saveAppearance();};
        layoutButton.setTooltip("Choose the deck layout and visible controls");
        layoutButton.onClick=[this]{showViewMenu();};
        addChildComponent(deckPair);
        deckPair.setTitle("Visible deck pair");
        deckPair.addItemList({"DECKS A / B","DECKS C / D"},1);
        deckPair.onChange=[this]{focusDeck(deckPair.getSelectedId()==2?2:0);resized();};
        addChildComponent(deckFocus);
        deckFocus.setTitle("Focused deck");
        deckFocus.setTooltip("Choose which deck to show in the one-deck view");
        deckFocus.addItemList({"DECK A","DECK B","DECK C","DECK D"},1);
        deckFocus.onChange=[this]{
            if(!isPositiveAndBelow(deckFocus.getSelectedItemIndex(),static_cast<int>(decks.size())))return;
            focusDeck(deckFocus.getSelectedItemIndex());
            resized();
        };
        audioButton.onClick=[this]{if(engine.running()||startAudioAfterScan)stopAudio();else openAudio();};
        libraryWatch.action=[this]{pollLibraryStamp();};library.refreshRequested=[this]{refreshDrives();};library.openRequested=[this](File root){openUsb(root);};
        library.loadRequested=[this](File root,int id,int deck,String contentId){focusDeck(deck);loadUsb(static_cast<size_t>(deck),root,id,contentId);resized();};
        library.chooseRequested=[this]{libraryChooser=std::make_unique<FileChooser>("Locate Rekordbox collection",File{},"*.db");libraryChooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectFiles,[safe=Component::SafePointer<Booth>(this)](const FileChooser& picker){if(!safe)return;const auto file=picker.getResult();if(!file.existsAsFile())return;auto roots=safe->library.roots;const auto found=std::find(roots.begin(),roots.end(),file);const auto id=found==roots.end()?static_cast<int>(roots.size()+1):static_cast<int>(found-roots.begin()+1);if(found==roots.end())roots.push_back(file);safe->library.setRoots(std::move(roots));safe->library.drives.setSelectedId(id);});};
        for(auto* c:std::initializer_list<Component*>{&master,&phonesLevel,&phonesMix,&masterLabel,&phonesLabel,&mixLabel,&masterMeter})addAndMakeVisible(c);
        addChildComponent(outputDevice);addChildComponent(routing);addChildComponent(refreshDevice);
        audioPreferences=syzygy::readAudioPreferences();
        routing.addItem("Stereo output",1);routing.addItem("Speakers 1-2 / headphones 3-4",2);
        routing.addItem("Auto: speakers + headphones when available",3);
        routing.setSelectedId(audioPreferences.automatic?3:audioPreferences.privateCue?2:1,dontSendNotification);
        updateOutputChoices();
        outputDevice.onChange=[this]{
            const int id=outputDevice.getSelectedId();
            if(id==1)audioPreferences.device.clear();
            else if(id>=2&&id-2<outputNames.size())audioPreferences.device=outputNames[id-2];
            else return;
            audioOutputFailure.clear();
            updateOutputChoices();
            queueAudioPreferences();
            refreshAudioSummary();
        };
        routing.setTooltip("Private headphone CUE needs an output exposing at least four channels");
        refreshDevice.onClick=[this]{scanOutputs();};
        routing.onChange=[this]{
            audioPreferences.automatic=routing.getSelectedId()==3;
            audioPreferences.privateCue=routing.getSelectedId()!=1;
            audioOutputFailure.clear();
            queueAudioPreferences();
            applyMonitoring();
            refreshAudioSummary();
        };
        syzygy::rotary(master,1);syzygy::rotary(phonesLevel,.7);syzygy::rotary(phonesMix,0);
        masterLabel.setText("MASTER",dontSendNotification);phonesLabel.setText("CUE LEVEL",dontSendNotification);mixLabel.setText("CUE / MIX",dontSendNotification);
        master.onValueChange=phonesLevel.onValueChange=phonesMix.onValueChange=[this]{applyMonitoring();};
        master.setTooltip("Local master output level");phonesLevel.setTooltip("Local headphone level on outputs 3-4");phonesMix.setTooltip("Headphones: selected CUE to shared master, equal-power blend");
        refreshAudioSummary();applyMonitoring();
        addAndMakeVisible(recordButton);recordButton.setEnabled(false);recordButton.setTooltip("Record the programme to stereo Float32 WAV; excludes local master and private CUE");recordButton.onClick=[this]{if(recording||recordOpening)finishRecording();else startRecording();};
        render.setTooltip("Writes an eight-second stereo Float32 deck preview to Documents/Syzygy Native Renders.");
        render.onClick=[this]{renderProgramme();};addAndMakeVisible(roomState);roomState.setText("Offline Solo",dontSendNotification);setSize(1440,900);beginMidiPick(false);refreshSyncControls();
    }
    ~Booth() override {
        PopupMenu::dismissAllActiveMenus();
        if(appearanceSaveTimer.isTimerRunning()){appearanceSaveTimer.stopTimer();saveAppearance();}
        themeChooser.reset();
        appearanceWindow.reset();
        cancelRoomEntry();
        libraryWatch.stopTimer();
        if(libraryCatalogueCancel)libraryCatalogueCancel->store(true);
        quantizationSaveTimer.stopTimer();if(quantizationSaveTimer.action)quantizationSaveTimer.action();

        for(auto& [key,asset]:sharedAssets)if(asset.cancel)asset.cancel->store(true);
        if(shared){shared->stop();shared.reset();}
        gridSaveTimer.stopTimer();flushGridSaves();closing->store(true);
        recordingFolderChooser.reset();recordingRecoveryChooser.reset();programmeWindow.reset();performanceWindow.reset();roomWindow.reset();audioWindow.reset();midiWindow.reset();midiPanel=nullptr;stopTimer();engine.stop();
        for(auto& flag:cancelled)if(flag)flag->store(true);
        for(auto& deck:decks)deck.cancelActiveAnalysis();
        for(size_t i=0;i<4;++i)cancelLoadPreflight(i);
        outputScanJobs.removeAllJobs(true,190000);
        for(auto& d:decks)d.cancelAutoCueJob();autoCueJobs.removeAllJobs(true,190000);
        recordingJobs.removeAllJobs(true,190000);engine.recorder.stop();preparationJobs.removeAllJobs(true,190000);analysisJobs.removeAllJobs(true,190000);jobs.removeAllJobs(true,190000);const auto wait=Time::getMillisecondCounter();while(saves.getNumJobs()>0&&Time::getMillisecondCounter()-wait<2000)Thread::sleep(5);saves.removeAllJobs(true,2000);setLookAndFeel(nullptr);
        // This generated application-owned directory is the only recursive target.
        if(tempRoot.getParentDirectory()==File::getSpecialLocation(File::tempDirectory)&&tempRoot.getFileName().startsWith("SyzygyNative-")&&!tempRoot.isSymbolicLink())tempRoot.deleteRecursively();
    }
    void beginDeckLoad(size_t index){
        auto& d=decks[index];
        d.stagingReplacement=false;
        d.cancelActiveAnalysis();
        localPreparing[index]=sharedTrackMode();localLoadAt[index]=sharedTrackMode()?shared->now():0;installedAsset[index].clear();
        displayAnchors[index].valid=false;
        if(engine.running()){++deckUnloadCalls[index];engine.unload(static_cast<int>(index));}d.engineReady=false;d.playing=false;
        const auto token=++d.generation;
        if(!sharedTrackMode()){soloImported[index]=false;soloLoopStages[index].clear();d.playbackRate=d.nominalRate=rate[index].getValue();soloTimeline.reset(static_cast<int>(index),token,0,d.playbackRate);soloProjectedAt[index]=0;}
        d.pendingAnalysis.reset();d.analysisInFlight=true;d.analysisError.clear();d.showTransferRetry(false);d.grid.setEnabled(false);d.autoLoop.setEnabled(false);
        d.wave.status="Preparing track in background...";d.wave.clearWaveData();d.overview.clearWaveData();d.wave.hotCues={};d.overview.hotCues={};d.hotLoopEnds={};d.wave.duration=d.overview.duration=0;d.track.reset();d.cancelAutoCueJob();d.suggestions={};d.refreshTrackDetails();d.refreshHot();d.resized();d.setPosition(0);d.repaint();
    }
    bool deckInUseForLoad(size_t index){
        const auto& d=decks[index];
        return d.playing||d.queuedStart||d.cueHeld||d.jog.active()||sharedJogBusy(index)||
               (engine.running()&&engine.snapshot().decks[index].playing);
    }
    bool canStartDeckLoad(size_t index,bool sharedLoad){
        if(deckInUseForLoad(index)){
            status.setText(decks[index].queuedStart?"Cancel queued playback before loading another track":
                "Pause this deck before loading another track",dontSendNotification);
            return false;
        }
        if(sharedLoad&&!shared->clock.synced()){
            status.setText("Wait for the shared clock before loading",dontSendNotification);
            return false;
        }
        return true;
    }
    bool canCommitStagedReplacement(size_t index){
        auto& d=decks[index];
        if(!d.stagingReplacement)return true;
        const auto deck=static_cast<int>(index);
        const bool inRoom=sharedTrackMode();
        bool committedPlay=false;
        if(inRoom){
            if(!shared->clock.synced()){
                d.stagingReplacement=false;
                d.loadSource=File{};
                status.setText("Replacement cancelled because the room clock is unavailable",dontSendNotification);
                return false;
            }
            for(const auto& action:shared->timelines.transportPlan(deck,shared->now()))
                committedPlay|=static_cast<bool>(action["playing"]);
        }else committedPlay=soloTimeline.pending(deck,engine.nowNs()*1e-6).has_value();
        if(committedPlay||pendingAudioPlays[index]||deckInUseForLoad(index)){
            d.stagingReplacement=false;
            d.loadSource=File{};
            status.setText("Replacement cancelled because the deck is in use",dontSendNotification);
            return false;
        }
        return true;
    }
    bool commitSoloReplacement(size_t index){
        if(!canCommitStagedReplacement(index))return false;
        beginDeckLoad(index);
        return true;
    }
    bool admitDecodedTrack(size_t index,const Track& track,bool receiver=false){
       #if defined(SYZYGY_SOURCE_ONLY)
        const auto decodedBytes=[](const Track& source){
            if(syzygy::DeckPcmCache::streams(static_cast<size_t>(source.frames),source.channels))
                return static_cast<int64>(syzygy::DeckPcmCache::cacheBytes(source.channels));
            return source.frames*source.channels*static_cast<int64>(sizeof(float));
        };
        // Admission covers the intended deck set, including decoded tracks
        // waiting for upload. The renderer also checks live allocations and leases.
        auto total=decodedBytes(track);
        for(size_t i=0;i<decks.size();++i)
            if(i!=index&&decks[i].track)total+=decodedBytes(*decks[i].track);
        const auto budget=decodedAudioBudgetForTest>0
            ?decodedAudioBudgetForTest:static_cast<juce::int64>(engine.sourcePcmBudget());
        if(total>budget){
            constexpr auto bytesPerMiB=1024.*1024.;
            const String error="Not enough deck audio memory ("+String(total/bytesPerMiB,1)+" MiB needed, "
                +String(budget/bytesPerMiB,1)+" MiB limit). Eject another track and retry.";
            if(receiver){
                auto& deck=decks[index];
                deck.loadError=error;
                deck.wave.status=error;
                deck.metadata.setText("Shared track waiting for deck memory",dontSendNotification);
                deck.metadata.setTooltip(error);
                deck.showTransferRetry(true);
                deck.retryTransfer.setButtonText("RETRY");
                deck.retryTransfer.setTooltip("Retry after ejecting another track");
                status.setText("Cannot load shared track: "+error,dontSendNotification);
                deck.repaint();
            }else if(decks[index].stagingReplacement){
                decks[index].stagingReplacement=false;
                reportDeckLoadError(index,error);
            }else failedPreparation(index,error);
            if(afterLoad)afterLoad();
            return false;
        }
       #else
        ignoreUnused(index,track,receiver);
       #endif
        return true;
    }
    void acceptSharedTrack(size_t index,const std::shared_ptr<Track>& track) {
        const auto current=shared->timelines.load(static_cast<int>(index));
        if(current["identity"].toString()==track->identity&&current["analysisHash"].toString().isNotEmpty()){
            localPreparing[index]=false;
            desiredLoad[index].clear();
            reconcileSharedDeck(index);
        }else{
            decks[index].show(track);
            restoreSoloCues(index);
            restoreGrid(index);
            publishSharedTrack(index);
        }
    }
    void load(size_t index,const File& file,var preparation={},File usbRoot={},int usbId=0,String contentId={}) {
        const bool sharedLoad=sharedTrackMode();
        if(sharedLoad&&isM4aSource(file)){
            startSharedLoadPreflight(index,file,preparation,{},0,{});
            return;
        }
        if(!canStartDeckLoad(index,sharedLoad))return;
        cancelLoadPreflight(index);
        cancelAudioPlay(index);
        auto& d=decks[index];
        const auto activeLoad=sharedLoad?shared->timelines.load(static_cast<int>(index)):var{};
        const bool keepCurrent=d.track&&(!sharedLoad||(!localPreparing[index]&&installedAsset[index]==assetKey(activeLoad)));
        const double requestedAt=sharedLoad?shared->now():0.;
        const auto roomEpoch=sharedEpoch;
        const auto roomLoad=loadStamp(activeLoad);
        d.loadSource=file;
        if(cancelled[index]&&(!keepCurrent||cancelled[index]!=d.activeAnalysisCancellation))
            cancelled[index]->store(true);
        const auto cancellation=cancelled[index]=std::make_shared<std::atomic_bool>(false);
        if(keepCurrent){
            d.stagingReplacement=true;
            status.setText("Preparing replacement track in background",dontSendNotification);
        }else beginDeckLoad(index);
        const auto token=d.generation+(keepCurrent?1:0);
        const auto pendingReplacement=[safe=Component::SafePointer<Booth>(this),index,token,keepCurrent]{
            if(!safe||!keepCurrent)return false;
            const auto& deck=safe->decks[index];
            return deck.stagingReplacement&&deck.generation+1==token;
        };
        const auto currentRequest=[safe=Component::SafePointer<Booth>(this),index,token,cancellation,pendingReplacement,
                                   sharedLoad,keepCurrent,roomEpoch,roomLoad]{
            if(!safe||cancellation->load())return false;
            if(sharedLoad&&(!safe->sharedTrackMode()||safe->sharedEpoch!=roomEpoch||
                           (keepCurrent&&loadStamp(safe->shared->timelines.load(static_cast<int>(index)))!=roomLoad)))return false;
            return safe->decks[index].generation==token||pendingReplacement();
        };
        const auto root=tempRoot;
        preparationJobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),index,file,root,cancellation,preparation,usbRoot,usbId,contentId,currentRequest,pendingReplacement,sharedLoad,requestedAt]()mutable {
            const auto completed=[safe,index,currentRequest,pendingReplacement,sharedLoad,requestedAt](std::shared_ptr<Track> track,String error,bool workerInvoked=false){
                MessageManager::callAsync([safe,index,currentRequest,pendingReplacement,sharedLoad,track,error,workerInvoked,requestedAt]{
                    if(!currentRequest())return;
                    auto& d=safe->decks[index];
                    if(track&&(pendingReplacement()||!d.track)&&!safe->admitDecodedTrack(index,*track))return;
                    if(pendingReplacement()){
                        if(!track){
                            d.stagingReplacement=false;
                            safe->reportDeckLoadError(index,error);
                            if(safe->afterLoad)safe->afterLoad();
                            return;
                        }
                        if(sharedLoad){
                            if(safe->canCommitStagedReplacement(index))safe->publishStagedRoomTrack(index,track,requestedAt,
                                [currentRequest,pendingReplacement]{return currentRequest()&&pendingReplacement();});
                            return;
                        }
                        if(!safe->commitSoloReplacement(index))return;
                    }
                    if(d.analysisInFlight&&d.track){
                        d.analysisInFlight=false;
                        d.activeAnalysisCancellation.reset();
                        if(track){
                            d.pendingAnalysis=track;
                            if(d.track->bands.empty()&&d.track->rgb.empty()){
                                d.wave.setWaveData(track->bands,track->rgb,track->duration);
                                d.overview.setWaveData(track->bands,track->rgb,track->duration);
                            }
                            d.wave.status="Analysis ready - pause to apply timing";
                            safe->installPendingAnalysis(index);
                        }else{
                            d.autoCueRequested=false;
                            d.analysisError=error;d.track->analysisWorkerInvoked=workerInvoked;d.grid.setEnabled(true);
                            d.wave.status="Analysis unavailable - audio remains playable";
                            safe->status.setText("Analysis failed: "+error+" | decoded audio retained",dontSendNotification);
                        }
                    }else if(track){
                        if(safe->sharedTrackMode()){
                            safe->acceptSharedTrack(index,track);
                        }else{safe->localPreparing[index]=false;d.show(track);safe->restoreSoloCues(index);safe->restoreGrid(index);if(safe->audioReady)safe->upload(index);if(d.autoCueOnLoad)safe->generateAutoCues(index);}
                    }else safe->failedPreparation(index,error);
                    if(safe->afterLoad)safe->afterLoad();
                });
            };
            try{
                if(usbId&&!preparation.isObject())preparation=libraryRead("track",usbRoot,usbId,root,{},cancellation,contentId);
                else if(!preparation.isObject())preparation=usbPreparationForFile(file,root,cancellation);
                auto track=decodeTrack(usbId?File(preparation["audio"].toString()):file,root,cancellation,preparation);
                track->savedSoloCues=syzygy::readSoloCues(syzygy::soloCueFolder(track->identity),track->duration);
                if(completeTrack(track,root,cancellation,preparation,{},false)){completed(track,{});return;}
                MessageManager::callAsync([safe,index,track,root,cancellation,preparation,completed,currentRequest,pendingReplacement,sharedLoad]{
                    // A room needs a complete analysis before it can publish a
                    // replacement. Keep the existing deck through that work.
                    if(!currentRequest()||!safe->admitDecodedTrack(index,*track)
                       ||(!sharedLoad&&pendingReplacement()&&!safe->commitSoloReplacement(index)))return;
                    // The renderer sees its own metadata snapshot, never the
                    // object still being mutated by the analysis worker.
                    if(!safe->sharedTrackMode()){
                        auto playable=std::make_shared<Track>(*track);playable->pcmOwner=track;
                        auto& d=safe->decks[index];d.show(playable);d.analysisInFlight=true;d.activeAnalysisCancellation=cancellation;
                        safe->restoreSoloCues(index);
                        d.wave.status="Audio decoded - analyzing timing and key...";safe->restoreGrid(index);
                        d.grid.setEnabled(d.grid.value.bpm>0);
                        if(safe->audioReady)safe->upload(index);safe->refreshSyncControls();
                    }
                    safe->analysisJobs.addJob(new Job([track,root,cancellation,preparation,completed]{
                        try{completeTrack(track,root,cancellation,preparation);completed(track,{});}
                        catch(const std::exception& e){completed({},e.what(),track->analysisWorkerInvoked);}
                    }),true);
                });
            }catch(const std::exception& e){completed({},e.what());}
        }),true);
    }
    bool canEditAutoCues(size_t i)const{
        const auto& deck=decks[i];
        if(!deck.track||deck.stagingReplacement)return false;
        if(!sharedTrackMode())return true;
        const auto load=shared->timelines.load(static_cast<int>(i));
        return shared->clock.synced()&&!localPreparing[i]&&desiredLoad[i]==loadStamp(load)&&
            installedAsset[i]==assetKey(load)&&load["peer"].toString()==shared->peerId();
    }
    void generateAutoCues(size_t i,bool requested=false){
        auto& deck=decks[i];
        if(!canEditAutoCues(i))return;
        if(deck.analysisInFlight||deck.pendingAnalysis){
            deck.autoCueRequested=true;
            if(requested)status.setText("Auto Cues will run when track analysis is ready",dontSendNotification);
            return;
        }
        deck.cancelAutoCueJob();
        const auto track=deck.track;
        if(!deck.cueGridUsable||track->bands.empty()||track->overviewOnly){
            if(requested)status.setText("Auto Cues need a usable beatgrid and three-band track analysis",dontSendNotification);
            return;
        }
        const auto grid=deck.grid.value;
        const auto revision=deck.autoCueRevision;
        const auto cancellation=std::make_shared<std::atomic_bool>(false);
        deck.autoCueCancellation=cancellation;
        const auto loadKey=sharedTrackMode()?loadStamp(shared->timelines.load(static_cast<int>(i))):String{};
        autoCueJobs.addJob(new Job([safe=SafePointer<Booth>(this),i,track,grid,revision,cancellation,loadKey,requested]{
            const auto cues=syzygy::houseCuePoints(grid,track->duration,track->bands,*cancellation);
            if(cancellation->load())return;
            MessageManager::callAsync([safe,i,track,grid,revision,cues,loadKey,requested]{
                if(!safe||safe->closing->load()||!safe->canEditAutoCues(i))return;
                auto& current=safe->decks[i];
                if(current.track!=track||current.autoCueRevision!=revision)return;
                const auto currentKey=safe->sharedTrackMode()?loadStamp(safe->shared->timelines.load(static_cast<int>(i))):String{};
                const auto& currentGrid=current.grid.value;
                if(loadKey!=currentKey||currentGrid.bpm!=grid.bpm||currentGrid.origin!=grid.origin||
                   currentGrid.variable!=grid.variable||currentGrid.beats!=grid.beats)return;
                static const char* names[]{"Mix In","8 bars to Drop","Drop","Mix Out"};
                const auto colours=Deck::defaultHotColors();
                size_t shown=0;
                for(size_t slot=0;slot<cues.size();++slot){
                    if(current.wave.hotCues[slot])continue;
                    const auto cue=cues[slot]?Deck::cueRecord(*cues[slot],names[slot],Deck::cueColorRecord(colours[slot]),{}):var{};
                    if(!cue.isVoid()||!current.suggestions[slot].isVoid())
                        if(current.onEditSuggestion(slot,cue)&&!cue.isVoid())++shown;
                }
                if(requested)safe->status.setText(shown?String(static_cast<int>(shown))+" House cue suggestions":
                    "No confident sections for available cue pads",dontSendNotification);
            });
        }),true);
    }
    bool installPendingAnalysis(size_t i){
        auto& d=decks[i];if(!d.pendingAnalysis||sharedTrackMode()||d.playing||d.queuedStart||d.cueHeld||d.jog.active()||pendingAudioPlays[i])return false;
        if(d.engineReady&&engine.running()&&engine.snapshot().decks[i].playing)return false;
        const bool keepGrid=d.grid.value.bpm>0;
        d.track=std::move(d.pendingAnalysis);d.settingGrid=true;
        if(keepGrid){d.grid.original=d.track->grid;d.grid.notify();}else d.grid.setGrid(d.track->grid);
        d.settingGrid=false;d.grid.setEnabled(true);d.analysisError.clear();d.wave.status.clear();d.refreshMetadata();
        if(d.autoCueOnLoad||d.autoCueRequested)generateAutoCues(i);
        refreshSyncControls();if(static_cast<int>(i)==fx.source.getSelectedId()-1){applyFx();sendFxGrid();}return true;
    }
    void failedPreparation(size_t index,const String& error){
        // Only the caller's still-current proposal may enter this rollback.
        decks[index].analysisInFlight=false;localPreparing[index]=false;if(sharedTrackMode())reconcileSharedDeck(index);
        reportDeckLoadError(index,error);
    }
    void reportDeckLoadError(size_t index,const String& error){
        auto& deck=decks[index];deck.loadError=error;deck.loadSource=File{};deck.wave.status=error;
        if(deck.track)deck.refreshMetadata();else deck.metadata.setText("Load failed | choose another track",dontSendNotification);deck.metadata.setTooltip(error);
        status.setText("Cannot load track: "+error,dontSendNotification);deck.repaint();
    }
    syzygy::SoloCues soloCueOverrides(const Track& track)const{
        auto overrides=track.savedSoloCues;
        const auto edits=sessionSoloCueEdits.find(track.soloIdentity());
        if(edits!=sessionSoloCueEdits.end())for(size_t i=0;i<overrides.size();++i)
            if(edits->second[i])overrides[i]=edits->second[i];
        return overrides;
    }
    void restoreSoloCues(size_t index){
        auto& d=decks[index];const auto overrides=soloCueOverrides(*d.track);
        for(size_t i=0;i<overrides.size();++i)if(overrides[i])d.applyHotSlot(i,*overrides[i]);
    }
    void saveSoloCue(size_t index,size_t slot,const var& cue){
        auto& activeDeck=decks[index];
        const auto& track=activeDeck.track;
        if(!track||!syzygy::validSoloCue(cue,track->duration))return;
        activeDeck.applyHotSlot(slot,cue);
        const auto identity=track->soloIdentity();
        const auto folder=syzygy::soloCueFolder(identity);
        if(folder==File{})return;
        sessionSoloCueEdits[identity][slot]=cue;
        for(auto& deck:decks)
            if(&deck!=&activeDeck&&deck.track&&deck.track->soloIdentity()==identity)deck.applyHotSlot(slot,cue);
        saves.addJob(new Job([folder,slot,cue,safe=Component::SafePointer<Booth>(this)]{
            try{syzygy::writeSoloCue(folder,slot,cue);}
            catch(const std::exception& e){
                const String error=e.what();
                MessageManager::callAsync([safe,error]{
                    if(safe&&!safe->closing->load())safe->status.setText("Hot cue applied, but could not save it: "+error,dontSendNotification);
                });
            }
        }),true);
    }
    File gridPath(const String& identity){const auto home=SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME","");
        const auto folder=(home.isEmpty()?File::getSpecialLocation(File::userApplicationDataDirectory):File(home)).getChildFile("SyzygyNativePreview/grids-v1");return folder.getChildFile(identity+".json");}
    void saveGrid(size_t i){
        if(sharedTrackMode()||!decks[i].track)return;
        const auto path=gridPath(decks[i].track->soloIdentity());
        pendingGridSaves[path.getFullPathName()]={path,std::make_shared<const syzygy::Grid>(decks[i].grid.value)};
        if(!gridSaveTimer.isTimerRunning())gridSaveTimer.startTimer(100);
    }
    void flushGridSaves(){
        gridSaveTimer.stopTimer();
        for(auto& [key,item]:pendingGridSaves){
            if(item.queued)continue;
            item.queued=true;
            saves.addJob(new Job([path=item.path,grid=item.grid,safe=Component::SafePointer<Booth>(this)]{
                String error;
                try{
                    if(path.getParentDirectory().createDirectory().failed())throw std::runtime_error("Cannot create grid cache directory");
                    Array<var> beats;
                    beats.ensureStorageAllocated(static_cast<int>(grid->beats.size()));
                    for(const auto beat:grid->beats)beats.add(beat);
                    const auto value=syzygy::object({{"bpm",grid->bpm},{"origin",grid->origin},{"variable",grid->variable},{"beats",beats}});
                    TemporaryFile temporary(path);
                    syzygy::writeJson(temporary.getFile(),value);
                    if(!temporary.overwriteTargetFileWithTemporary())throw std::runtime_error("File replacement failed");
                }catch(const std::exception& e){error=e.what();}
                MessageManager::callAsync([safe,path,grid,error]{
                    if(!safe||safe->closing->load())return;
                    const auto pending=safe->pendingGridSaves.find(path.getFullPathName());
                    // A completed write only retires its own edit. A newer edit
                    // remains authoritative even if its write has not started.
                    if(pending==safe->pendingGridSaves.end()||pending->second.grid!=grid)return;
                    if(error.isEmpty())safe->pendingGridSaves.erase(pending);
                    else safe->status.setText("Grid applied, but could not save it: "+error,dontSendNotification);
                });
            }),true);
        }
    }
    std::optional<syzygy::Grid> savedGrid(const Track& track){
        const auto path=gridPath(track.soloIdentity());
        const auto timeLimit=std::max(172800.,track.duration+86400.);
        const auto validTime=[timeLimit](double time){
            return std::isfinite(time)&&std::abs(time)<=timeLimit;
        };
        const auto validTiming=[&](double bpm,double origin){return bpm>=20&&bpm<=400&&validTime(origin);};
        if(const auto pending=pendingGridSaves.find(path.getFullPathName());pending!=pendingGridSaves.end()){
            const auto& grid=*pending->second.grid;
            return validTiming(grid.bpm,grid.origin)?std::optional{grid}:std::nullopt;
        }

        constexpr int maxGridBytes=16*1024*1024;
        constexpr int maxGridBeats=500000;
        FileInputStream input(path);
        if(!input.openedOk()||input.getTotalLength()>maxGridBytes)return {};
        MemoryBlock bytes;
        if(input.readIntoMemoryBlock(bytes,maxGridBytes+1)>maxGridBytes||input.getStatus().failed())return {};
        var value;
        if(JSON::parse(String::createStringFromData(bytes.getData(),static_cast<int>(bytes.getSize())),value).failed()
           ||!value.isObject())return {};
        if(!syzygy::eventNumber(value["bpm"])||!syzygy::eventNumber(value["origin"])||
           !value["variable"].isBool()||!validTiming(value["bpm"],value["origin"]))return {};

        syzygy::Grid saved{static_cast<double>(value["bpm"]),static_cast<double>(value["origin"]),{},
                           static_cast<bool>(value["variable"])};
        const auto* beats=value["beats"].getArray();
        if(!saved.variable){
            // Older constant-grid files omit the beat array.
            if(value.hasProperty("beats")&&(!beats||!beats->isEmpty()))return {};
            return saved;
        }
        if(!beats||beats->size()<2||beats->size()>maxGridBeats)return {};
        saved.beats.reserve(static_cast<size_t>(beats->size()));
        for(const auto& entry:*beats){
            const double beat=entry;
            if(!syzygy::eventNumber(entry)||!validTime(beat)||
               (!saved.beats.empty()&&beat<=saved.beats.back()))return {};
            saved.beats.push_back(beat);
        }
        return saved;
    }
    void restoreGrid(size_t i){auto& d=decks[i];if(auto grid=savedGrid(*d.track)){
        d.settingGrid=true;d.grid.value=std::move(*grid);d.grid.notify();d.settingGrid=false;
    }}
    // Resolve the frozen library selection and prepare M4A off-thread before
    // committing a new deck load. A later catalogue cannot redirect it.
    void startSharedLoadPreflight(size_t index,const File& file,var preparation,
                                  const File& root,int id,const String& contentId){
        if(!canStartDeckLoad(index,true))return;
        auto& d=decks[index];
        cancelLoadPreflight(index);
        // A first load may already be awaiting registration without having
        // installed a room deck. Retire its generation before the lookup.
        if(localPreparing[index]){
            if(cancelled[index])cancelled[index]->store(true);
            beginDeckLoad(index);
            localPreparing[index]=false;
            d.analysisInFlight=false;
            d.loadSource=File{};
            d.loadError.clear();
            d.title.setText("No track loaded",dontSendNotification);
            d.metadata.setText({},dontSendNotification);
            d.metadata.setTooltip({});
            reconcileSharedDeck(index);
        }else if(d.stagingReplacement){
            if(cancelled[index])cancelled[index]->store(true);
            d.stagingReplacement=false;
            d.loadSource=File{};
        }
        status.setText(id?"Resolving library selection...":"Preparing M4A for the room...",dontSendNotification);
        auto cancel=std::make_shared<std::atomic_bool>(false);
        loadPreflightCancel[index]=cancel;
        ++loadPreflightStarts[index];
        const auto serial=loadRequestSerial[index];
        const auto roomEpoch=sharedEpoch;
        const auto deckGeneration=d.generation;
        const auto roomLoad=loadStamp(shared->timelines.load(static_cast<int>(index)));
        const double requestedAt=shared->now();
        const auto temporary=tempRoot;
        const auto resolution=libraryPreflightForTest;
        std::shared_ptr<std::atomic_bool> gate;
        if(libraryPreflightGateForTest)libraryPreflightGateForTest(index,gate);
        preparationJobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),index,cancel,serial,roomEpoch,deckGeneration,roomLoad,
            file,preparation,root,id,contentId,temporary,resolution,gate,requestedAt]()mutable{
            while(gate&&!gate->load()&&!cancel->load())Thread::sleep(1);
            File audio=file;String error;std::shared_ptr<Track> converted;
            try{
                if(cancel->load())return;
                if(id){
                    preparation=resolution?resolution(root,id,contentId)
                        :libraryRead("track",root,id,temporary,{},cancel,contentId);
                    const auto path=preparation["audio"].toString();
                    if(!File::isAbsolutePath(path))throw std::runtime_error("Library selection has no resolved audio file");
                    audio=File(path);
                }
                if(!audio.existsAsFile())throw std::runtime_error(id?"Library audio file is no longer available":"Audio file is no longer available");
                if(isM4aSource(audio)){
                    if(!preparation.isObject())preparation=usbPreparationForFile(audio,temporary,cancel);
                    converted=prepareRoomM4a(audio,temporary,cancel,preparation);
                }
            }catch(const std::exception& e){
                error=isM4aSource(audio)?"Cannot prepare M4A for the room: "+String(e.what()):String(e.what());
            }
            if(cancel->load())return;
            MessageManager::callAsync([safe,index,cancel,serial,roomEpoch,deckGeneration,roomLoad,audio,preparation,converted,error,requestedAt]{
                if(!safe||cancel->load())return;
                if(!safe->sharedTrackMode()||safe->sharedEpoch!=roomEpoch)return;
                if(safe->loadRequestSerial[index]!=serial)return;
                safe->loadPreflightCancel[index].reset();
                const auto& deck=safe->decks[index];
                if(deck.generation!=deckGeneration||
                   loadStamp(safe->shared->timelines.load(static_cast<int>(index)))!=roomLoad)return;
                if(!safe->shared->clock.synced()){
                    safe->status.setText("Replacement cancelled because the room clock is unavailable",dontSendNotification);
                    return;
                }
                if(safe->pendingAudioPlays[index]||safe->deckInUseForLoad(index)){
                    safe->status.setText("Replacement cancelled because the deck is in use",dontSendNotification);
                    return;
                }
                if(!error.isEmpty()){safe->reportDeckLoadError(index,error);return;}
                if(!converted){safe->load(index,audio,preparation);return;}
                if(safe->cancelled[index])safe->cancelled[index]->store(true);
                safe->decks[index].loadSource=converted->source;
                if(deck.track&&!safe->localPreparing[index]
                    &&safe->installedAsset[index]==assetKey(safe->shared->timelines.load(static_cast<int>(index)))){
                    safe->cancelled[index]=cancel;
                    safe->decks[index].stagingReplacement=true;
                    if(safe->admitDecodedTrack(index,*converted)&&safe->canCommitStagedReplacement(index))
                        safe->publishStagedRoomTrack(index,converted,requestedAt,
                        [safe,index,cancel,roomEpoch,deckGeneration,roomLoad]{
                            return safe&&!cancel->load()&&safe->sharedTrackMode()&&safe->sharedEpoch==roomEpoch
                                &&safe->decks[index].generation==deckGeneration&&safe->decks[index].stagingReplacement
                                &&loadStamp(safe->shared->timelines.load(static_cast<int>(index)))==roomLoad;
                        });
                    return;
                }
                safe->beginDeckLoad(index);
                if(!safe->admitDecodedTrack(index,*converted))return;
                safe->acceptSharedTrack(index,converted);
                if(safe->afterLoad)safe->afterLoad();
            });
        }),true);
    }
    void loadUsb(size_t index,const File& root,int id,String contentId={}){
        if(sharedTrackMode()){startSharedLoadPreflight(index,{}, {},root,id,contentId);return;}
        load(index,{}, {},root,id,contentId);}
    bool libraryNeedsDeckFocus() const {
        return !singleDeck&&!pairDecks&&(getHeight()<740||(fxOpen&&getHeight()<850))
            &&std::any_of(decks.begin(),decks.end(),[](const Deck& d){return d.gridOpen;});
    }
    void chooseTrackFile(size_t deck){
        if(decks[deck].playing||decks[deck].queuedStart||decks[deck].jog.active()){
            status.setText("Pause this deck before loading another track",dontSendNotification);
            return;
        }
        chooser=std::make_unique<FileChooser>("Open audio",File{},"*.wav;*.mp3;*.flac;*.aif;*.aiff;*.ogg;*.m4a");
        chooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectFiles,
            [safe=SafePointer<Booth>(this),deck](const FileChooser& c){
                if(!safe||!c.getResult().existsAsFile())return;
                safe->focusDeck(static_cast<int>(deck));
                safe->load(deck,c.getResult());
                safe->resized();
            });
    }
    void toggleLibrary(){
        if(library.isVisible()){
            libraryOpen=false;
            resized();
        }else{
            if(libraryNeedsDeckFocus()){
                const auto editing=std::find_if(decks.begin(),decks.end(),[](const Deck& d){return d.gridOpen;});
                if(editing!=decks.end())focusDeck(static_cast<int>(editing-decks.begin()));
            }
            showLibrary();
        }
        if(midiPicker.isVisible()){
            midiPicker.repaint();
            midiPicker.grabKeyboardFocus();
        }
    }
    void showLibrary(){
        libraryOpen=true;
        if(libraryNeedsDeckFocus())setSingleDeck(true);
        else resized();
        if(library.roots.empty())refreshDrives();
    }
    void applyDiscoveredLibrarySources(std::vector<File> matches){
        const auto selected=library.selectedSource();
        const bool discovered=std::find(matches.begin(),matches.end(),selected)!=matches.end();
        if(selected==File{}||(!discovered&&!selected.hasFileExtension("db"))){
            library.setRoots(std::move(matches));
            return;
        }
        // A located collection can be newer than this discovery result.
        // Keep its selection while loading, as well as its cached rows later.
        if(!discovered)matches.push_back(selected);
        library.setRoots(std::move(matches),true);
        if(libraryReadSource==selected)library.showCatalogueNotice("Reading rekordbox playlists...");
        else openUsb(selected,true);
    }
    void refreshDrives(){library.showCatalogueNotice("Finding installed collections and USB exports...");
        const auto temporary=tempRoot;const auto cancel=closing;const auto previous=library.roots;jobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),temporary,cancel,previous]{Array<File> roots;File::findFileSystemRoots(roots);std::vector<File> matches;
            try{const auto sources=libraryRead("sources",File::getSpecialLocation(File::userHomeDirectory),0,temporary,{},cancel);if(auto* list=sources["sources"].getArray())for(const auto& source:*list)matches.emplace_back(source.toString());}catch(...){}
            for(const auto& root:previous)if(root.hasFileExtension("db")&&root.existsAsFile()&&std::find(matches.begin(),matches.end(),root)==matches.end())matches.push_back(root);
            for(const auto& root:roots)if(hasUsbExport(root))matches.push_back(root);
           #if JUCE_MAC
            for(const auto& root:File("/Volumes").findChildFiles(File::findDirectories,false))if(hasUsbExport(root))matches.push_back(root);
           #endif
            MessageManager::callAsync([safe,matches=std::move(matches)]()mutable{if(safe)safe->applyDiscoveredLibrarySources(std::move(matches));});}),true);}
    void openUsb(const File& root,bool preserve=false){
        if(libraryCatalogueCancel)libraryCatalogueCancel->store(true);
        const auto cancel=libraryCatalogueCancel=std::make_shared<std::atomic_bool>(false);
        const auto generation=++libraryGeneration;
        const auto temporary=tempRoot;
        libraryReadSource=root;
        libraryWatch.stopTimer();
        preserve=preserve&&library.catalogueMatches(root);
        if(!preserve)library.setCatalog({});
        library.showCatalogueNotice("Reading rekordbox playlists...");
        jobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),generation,root,temporary,preserve,cancel]{
            if(cancel->load())return;
            var data;String error;const auto stamp=collectionFileStamp(root);
            using PreparedIndex=std::pair<std::vector<juce::String>,std::unordered_map<int,int>>;
            auto prepared=std::make_shared<PreparedIndex>();
            try{
                data=libraryRead("catalog",root,0,temporary,{},cancel);
                if(cancel->load())return;
                syzygy::UsbBrowser::buildIndex(data,prepared->first,prepared->second);
            }catch(const std::exception& e){error=e.what();}
            if(cancel->load())return;
            MessageManager::callAsync([safe,generation,root,data,error,stamp,preserve,prepared,cancel]{
                if(!safe||cancel->load()||safe->libraryGeneration!=generation)return;
                safe->libraryCatalogueCancel.reset();
                safe->libraryReadSource=File{};
                if(safe->library.selectedSource()==root){
                    safe->libraryLoadedStamp=stamp;
                    if(error.isEmpty())safe->library.setCatalog(data,preserve,&prepared->first,&prepared->second);
                    else safe->library.showCatalogueNotice(error);
                }
                safe->updateLibraryWatch();
            });}),true);}
    void updateLibraryWatch(){if(library.isVisible()&&!libraryReadPending()&&library.catalogueMatches(library.selectedSource())&&library.catalog["sourceKind"].toString()=="collection"){if(!libraryWatch.isTimerRunning())libraryWatch.startTimer(3000);}else libraryWatch.stopTimer();}
    void pollLibraryStamp(){
        if(libraryStampPending||libraryReadPending()||!isShowing()||(getPeer()&&getPeer()->isMinimised()))return;
        const auto root=library.selectedSource();if(!root.hasFileExtension("db")||!library.catalogueMatches(root))return;const auto generation=libraryGeneration;libraryStampPending=true;
        jobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),root,generation]{const auto stamp=collectionFileStamp(root);MessageManager::callAsync([safe,root,generation,stamp]{if(!safe)return;safe->libraryStampPending=false;if(safe->libraryGeneration==generation&&safe->library.selectedSource()==root&&safe->library.isVisible()&&!safe->libraryReadPending()&&stamp!=safe->libraryLoadedStamp)safe->openUsb(root,true);});}),true);
    }
    void upload(size_t i){
        auto& d=decks[i];
        if(!d.track)return;
        if(sharedTrackMode()){
            if(sharedAdmissionBlocked[i].isNotEmpty())return;
            if(installedAsset[i]!=assetKey(shared->timelines.load(static_cast<int>(i))))return;
        }
        ++deckUploadCalls[i];
        const auto token=d.generation;auto track=d.track;
        const auto epoch=audioEpoch;
        engine.load(static_cast<int>(i),track->pcm,track->frames,track->sampleRate,track->channels,track,[safe=Component::SafePointer<Booth>(this),i,token,epoch](bool ok){MessageManager::callAsync([safe,i,token,epoch,ok]{if(safe&&safe->decks[i].generation==token&&safe->audioEpoch==epoch&&safe->audioReady&&safe->engine.running()){
            if(ok){safe->engine.send(syzygy::object({{"t","gain"},{"deck",static_cast<int>(i)},{"value",1}}));safe->engine.send(syzygy::object({{"t","mt"},{"deck",static_cast<int>(i)},{"on",safe->mt[i].getToggleState()},{"studio",true}}));}
            if(ok){safe->applyChannel(i);safe->engine.send(syzygy::object({{"t","jogmode"},{"deck",static_cast<int>(i)},{"cdj",!safe->decks[i].vinyl.getToggleState()}}));}safe->decks[i].engineReady=ok;safe->refreshSyncControls();if(ok&&safe->sharedTrackMode()){safe->sharedServo[i].policy.placedAt=syzygy::SharedSession::localNow();safe->engine.command(syzygy::object({{"t","trim"},{"deck",static_cast<int>(i)},{"value",safe->sharedServo[i].policy.clockTrim}}));safe->applySharedTransport(i);}if(ok&&safe->sharedTrackMode())safe->applySharedJog(i);if(ok&&safe->decks[i].wave.loopActive&&!safe->sharedTrackMode())safe->decks[i].sendLoop();safe->status.setText(ok?"Native audio ready | "+safe->engine.snapshot().device:"Deck buffering stopped",dontSendNotification);}});});}
    double position(size_t i){const auto s=engine.snapshot();auto p=s.decks[i];const bool gesture=sharedJogBusy(i)||decks[i].jog.active()||Time::getMillisecondCounterHiRes()<decks[i].jogDisplayUntil;if(!decks[i].playing&&!gesture)return decks[i].wave.position;
        const auto now=engine.nowNs();const auto loopState=sharedTrackMode()?shared->timelines.loopAt(static_cast<int>(i),shared->now()):var{};
        const auto wrap=[&](double pos){const auto& w=decks[i].wave;if(sharedTrackMode())pos=syzygy::foldLoopPosition(pos,decks[i].playbackRate,loopState);else if(w.loopActive&&w.loopEnd>w.loopStart&&pos>=w.loopEnd)pos=w.loopStart+std::fmod(pos-w.loopStart,w.loopEnd-w.loopStart);return jlimit(0.0,w.duration,pos);};
        const auto& raw=s.servoLatest[i];if(sharedTrackMode()&&!gesture&&raw.correlated&&raw.trackId==engine.expectedTrackId(i)&&raw.renderHostNs>0){p.pos=raw.rawPosition;p.hostNs=static_cast<int64>(raw.renderHostNs);}
        const auto& jog=decks[i].jog;const auto velocity=sharedJogBusy(i)?(sharedJog[i].active?(sharedJog[i].scratch?sharedJog[i].hand:(decks[i].playing?decks[i].playbackRate*(1+sharedJog[i].hand*.08):0)):(decks[i].playing?decks[i].playbackRate:0)):(jog.active()?(jog.scratch()?jog.hand:(decks[i].playing?decks[i].playbackRate*(1+jog.hand*.08):0)):(decks[i].playing?decks[i].playbackRate:0));const auto actual=wrap(p.pos+jlimit(0.,.05,(now-p.hostNs)*1e-9)*velocity);auto& a=displayAnchors[i];
        // At natural EOF the engine can stop before the UI reaches its last pixel.
        // Use its terminal position only for the current track and transport.
        const auto& native=s.decks[i];
        const auto duration=decks[i].wave.duration;
        const bool looping=sharedTrackMode()?static_cast<bool>(loopState["active"]):decks[i].wave.loopActive;
        if(!gesture&&!looping&&duration>0&&!native.playing&&native.pos>=duration
           &&native.trackId>0&&native.trackId==engine.expectedTrackId(static_cast<int>(i))
           &&native.hostNs>0&&(!a.valid||(s.positionReports>a.report&&native.hostNs>=a.at)))
            return duration;
        if(a.valid){const auto expected=wrap(a.pos+(now-a.at)*1e-9*a.rate);
            // Keep the immediate local line until fresh native telemetry confirms
            // it. Old reports must not visually undo a seek or hot-cue trigger.
            if(s.positionReports>a.report&&p.hostNs>=a.at&&p.playing&&std::abs(wrap(p.pos)-wrap(a.pos+(p.hostNs-a.at)*1e-9*a.rate))<.04)a.valid=false;
            else if(now-a.at<700000000)return expected;
            else {a.valid=false;status.setText("Deck timing report differs from the last action",dontSendNotification);}}
        return p.hostNs>0&&(p.playing||gesture)?actual:decks[i].wave.position;}
    void stopDeckAtTrackEnd(size_t index){
        auto& deck=decks[index];
        if(!deck.playing||deck.wave.position<deck.wave.duration-.001||deck.jog.active()||sharedJogBusy(index))return;
        // The playhead can enter the end tolerance before the renderer wraps
        // a tail loop. A room uses the loop effective now, not a queued edit.
        const bool looping=sharedTrackMode()
            ?static_cast<bool>(shared->timelines.loopAt(static_cast<int>(index),shared->now())["active"])
            :deck.wave.loopActive;
        if(!looping)deck.transport(deck.wave.duration,false,false);
    }
    void updateDeckPlayhead(size_t index){
        auto& deck=decks[index];
        auto& checkpoint=sharedJog[index].pausedPlayhead;
        if(checkpoint){
            if(sharedJogBusy(index)&&!deck.playing&&checkpoint->awaiting(engine.snapshot(),index,engine.expectedTrackId(index),engine.nowNs())){
                deck.setPosition(checkpoint->position);
                return;
            }
            checkpoint.reset();
        }
        deck.setPosition(position(index));
    }
    String outputChoiceProblem()const{
        if(outputChoiceAvailable)return audioOutputFailure;
        if(scanningOutputs)return "Checking saved output...";
        return "Saved output unavailable. Connect it and refresh, or choose a different output.";
    }
    var audioState(){const auto state=engine.snapshot();return syzygy::object({{"running",engine.running()},{"ready",audioReady},{"device",state.device},{"rate",state.rate},{"channels",state.channels},{"outputProblem",outputChoiceProblem()}});}
    void refreshAudioSummary(){
        const bool running=engine.running();const auto state=engine.snapshot();audioButton.setButtonText(audioReady?"Disable audio":running||startAudioAfterScan?"Cancel opening":"Enable audio");
        outputDevice.setEnabled(!running);routing.setEnabled(!running);refreshDevice.setEnabled(!running&&!scanningOutputs);
        const auto problem=outputChoiceProblem();
        const String text=audioReady?(state.channels>=4?"Main + CUE: ":"Stereo: ")+state.device:running?"Opening output...":startAudioAfterScan?"Checking audio output...":problem.isNotEmpty()?problem:"Audio off / PLAY to start";
        audioSummary.setText(text,dontSendNotification);audioSummary.setTooltip(text);
        if(audioWindow)audioWindow->panel->refresh();
    }
    void showAudio(){
        const bool opening=!audioWindow||!audioWindow->isVisible();
        if(!audioWindow){audioWindow=std::make_unique<syzygy::AudioWindow>(outputDevice,routing,refreshDevice,audioButton);audioWindow->setLookAndFeel(&skin);audioWindow->panel->readState=[this]{return audioState();};}
        refreshAudioSummary();themeWindow(*audioWindow,skin);audioWindow->setVisible(true);audioWindow->toFront(true);audioWindow->panel->begin();if(opening&&!engine.running())scanOutputs();
    }
    void setProgrammeOutput(bool on){
        try{if(on){if(!audioReady)throw std::runtime_error("Start audio before enabling the programme feed");engine.programmeOutput.start(engine.snapshot().rate);}
            else engine.programmeOutput.stop();
        }catch(const std::exception& e){status.setText("Programme output: "+String(e.what()),dontSendNotification);}
        if(programmeWindow)programmeWindow->panel->refresh();
    }
    void showProgrammeOutput(){
        if(!programmeWindow){programmeWindow=std::make_unique<syzygy::ProgrammeOutputWindow>();programmeWindow->setLookAndFeel(&skin);
            programmeWindow->panel->readState=[this]{auto r=engine.programmeOutput.report();r.getDynamicObject()->setProperty("audioReady",audioReady);return r;};
            programmeWindow->panel->change=[this](bool on){setProgrammeOutput(on);};}
        themeWindow(*programmeWindow,skin);programmeWindow->setVisible(true);programmeWindow->toFront(true);programmeWindow->panel->begin();
    }
    String audioPlayPlan(size_t i)const{return sharedTrackMode()?JSON::toString(var(shared->timelines.transportPlan(static_cast<int>(i),shared->now())),true):String{};}
    void cancelAudioPlay(size_t i){pendingAudioPlays[i].reset();decks[i].setAudioPending(false);}
    void showAudioOutputFailure(const String& error){
        audioOutputFailure=error;
        status.setText(error,dontSendNotification);
        refreshAudioSummary();
    }
    bool openAudio(){
        if(engine.running())return true;
        if(!outputChoiceAvailable){status.setText(outputChoiceProblem(),dontSendNotification);return false;}
        audioOutputFailure.clear();
        try{if(audioStarter){if(audioStarter()){refreshAudioSummary();return true;}showAudioOutputFailure("Audio could not be opened. Check the selected output and press PLAY to retry.");return false;}
            ++audioEpoch;
            const auto selected=audioPreferences.device;
           #if defined(SYZYGY_SOURCE_ONLY)
            engine.startSourceDevice(selected,routing.getSelectedId()==1?2:4,routing.getSelectedId()==3);
           #else
            engine.start(engineFile(),false,{},selected);
           #endif
            audioStarted=Time::getMillisecondCounterHiRes();refreshAudioSummary();startTimerHz(60);status.setText("Opening audio...",dontSendNotification);return true;
        }catch(const std::exception& e){showAudioOutputFailure("Audio could not be opened: "+String(e.what()));return false;}
    }
    void tickAudioPlays(){
        const double now=Time::getMillisecondCounterHiRes();for(size_t i=0;i<4;++i)if(pendingAudioPlays[i]){const auto request=*pendingAudioPlays[i];auto& d=decks[i];
            if(!d.track||request.generation!=d.generation){cancelAudioPlay(i);continue;}
            if(now-request.requested>10000){cancelAudioPlay(i);status.setText("Audio is not ready. Check the output and track, then press PLAY to retry.",dontSendNotification);continue;}
            if(sharedTrackMode()&&request.sharedPlan!=audioPlayPlan(i)){cancelAudioPlay(i);status.setText("The shared deck changed while audio opened; following the room",dontSendNotification);continue;}
            if(!audioReady||!d.engineReady)continue;
            if(sharedTrackMode()&&(!shared->clock.synced()||!engine.renderClockReady()||installedAsset[i]!=assetKey(shared->timelines.load(static_cast<int>(i)))))continue;
            // Existing room playback is already submitted by reconciliation.
            cancelAudioPlay(i);if(!request.followRoom)d.transport(request.position,true,false);
        }
    }
    void stopAudio(){
        startAudioAfterScan=false;
        if(cancelRoomEntry())refreshRoom();
        for(size_t i=0;i<4;++i){cancelLoadPreflight(i);cancelAudioPlay(i);}for(size_t i=0;i<4;++i)flushSharedGrid(i);finishSharedJogForStop();ScopedValueSetter<bool> suppress(applyingShared,true);sharedJog={};localJog={};appliedTransport={};submittedTransports={};submittedLoops={};for(size_t i=0;i<4;++i)resetSharedServo(i);if(shared)shared->clock.audioLive=false;for(auto& d:decks){d.wave.endGesture();d.jog.end(Time::getMillisecondCounterHiRes(),true);}finishRecording();recordButton.setEnabled(false);stopTimer();++audioEpoch;engine.stop();audioReady=false;outputDevice.setEnabled(true);routing.setEnabled(true);refreshDevice.setEnabled(true);for(auto& c:channels){c.meter.reset();c.inputSignal.reset();syzygy::applyKnobSignal(c.fader,c.inputSignal);}masterMeter.reset();masterInputSignal.reset();syzygy::applyKnobSignal(master,masterInputSignal);for(auto& a:displayAnchors)a.valid=false;refreshAudioSummary();for(auto& d:decks){d.cueHeld=false;d.cueWasPlaying=false;d.playing=false;d.wave.setMoving(false);d.engineReady=false;d.play.setButtonText("PLAY");d.unload.setEnabled(true);}for(size_t i=0;i<4;++i){soloImported[i]=false;soloLoopStages[i].clear();decks[i].playbackRate=decks[i].nominalRate=rate[i].getValue();soloTimeline.reset(static_cast<int>(i),decks[i].generation,decks[i].wave.position,rate[i].getValue());soloProjectedAt[i]=0;}for(size_t i=0;i<4;++i)installPendingAnalysis(i);refreshSyncControls();status.setText("Native audio stopped",dontSendNotification);}
    void applyChannel(size_t i){if(!engine.running())return;auto& c=channels[i];const auto node="strip"+String(static_cast<int>(i));
        for(const auto& value:std::initializer_list<std::pair<String,double>>{{"model",2},{"trim",c.trim.getValue()},{"eqHi",c.hi.getValue()},{"eqMidHi",c.mid.getValue()},{"eqLo",c.low.getValue()},{"colorType",fx.color.selectedType},{"colorOn",1},{"color",c.filter.getValue()},{"fader",c.fader.getValue()}})engine.send(syzygy::mixerParam(node,value.first,value.second));applySoundColorFx();}
    Slider* sharedSlider(const String& path){if(!syzygy::mixerControlPath(path))return nullptr;auto& c=channels[static_cast<size_t>(path[2]-'0')];const auto name=path.substring(4);return name=="trim"?&c.trim:name=="eqHi"?&c.hi:name=="eqMidHi"?&c.mid:name=="eqLo"?&c.low:name=="color"?&c.filter:&c.fader;}
    void refreshCrossfader(bool force=false){
        if constexpr(!syzygy::EngineFileHost::sourceOnly)return;
        const bool enabled=!shared||!shared->active()||shared->crossfaderReady();
        crossfader.setEnabled(enabled);
        if(!audioReady||!engine.running())return;
        const auto gains=enabled?crossfader.gains():syzygy::bypassCrossfader;
        if(!force&&sentCrossfader==gains)return;
        sentCrossfader=gains;
        Array<var> values;
        for(double gain:gains)values.add(gain);
        engine.send(syzygy::object({{"t","crossfader"},{"gains",values}}));
    }
    void seedCrossfader(){
        if constexpr(!syzygy::EngineFileHost::sourceOnly)return;
        shared->control("xf.pos",crossfader.position.getValue());
        shared->control("xf.curve",crossfader.curve.getSelectedId()-1);
        for(size_t i=0;i<crossfader.routes.size();++i)
            shared->control(crossfader.routePath(i),crossfader.routes[i].getSelectedId()-1);
    }
    void startShared(const var& config){
        ++sharedEpoch;for(auto& [key,asset]:sharedAssets)if(asset.cancel)asset.cancel->store(true);if(shared)shared->stop();sharedAssets.clear();publications.clear();requestedAssets.clear();desiredLoad={};installedAsset={};appliedTransport={};submittedTransports={};submittedLoops={};loopProjection={};cueProjection={};gridProjection={};pendingSharedGrids={};lastSharedGridSend={};sharedGridSent={};localPreparing={};sharedServo={};sharedJog={};localJog={};jogStats={};servoWasShared=false;
        sharedTracks=static_cast<bool>(config["sharedTracks"]);shared=std::make_unique<syzygy::SharedSession>();
        roomFxAtStart=fx.controlValues();
        roomFxAtStart.merge(fx.color.controlValues());
        if(config["mode"].toString()=="join"){
            crossfader.apply("xf.pos",.5);
            crossfader.apply("xf.curve",1);
            for(size_t i=0;i<crossfader.routes.size();++i)crossfader.apply(crossfader.routePath(i),1);
        }
        shared->syncMetadata=[this](int deck)->std::optional<std::pair<double,double>>{if(deck<0||deck>=4)return {};const auto i=static_cast<size_t>(deck);if(!decks[i].track||installedAsset[i]!=assetKey(shared->timelines.load(deck)))return {};return std::pair{decks[i].grid.value.bpm,decks[i].grid.value.origin};};
        shared->syncPositionOverride=[this](int deck)->std::optional<double>{const auto i=static_cast<size_t>(deck);if(sharedJogBusy(i)||decks[i].jog.active())return position(i);return {};};
        shared->clockStepped=[this]{fxGridSent=false;if(audioReady)sendFxGrid();};
        shared->seed=[this]{seedCrossfader();for(int i=0;i<4;++i)for(const auto* name:{"trim","eqHi","eqMidHi","eqLo","color","fader"}){const auto path="ch"+String(i)+"."+name;shared->control(path,sharedSlider(path)->getValue());}if(sharedTracks)for(const auto& [path,value]:fx.controlValues())shared->control(path,value);if(sharedTracks)for(const auto& [path,value]:fx.color.controlValues())shared->control(path,value);if(sharedTracks)for(size_t i=0;i<4;++i)shared->control("deck"+String(static_cast<int>(i))+".masterTempo",mt[i].getToggleState()?1.:0.);if(sharedTracks){for(size_t i=0;i<4;++i)shared->control("deck"+String(static_cast<int>(i))+".jogMode",decks[i].vinyl.getToggleState()?1.:0.);for(int i=0;i<4;++i)shared->control("deck"+String(i)+".quantize",decks[static_cast<size_t>(i)].quantization().encode());shared->control("session.masterDeck",soloMaster);for(int i=0;i<4;++i)shared->control("deck"+String(i)+".syncOn",soloSyncOn[static_cast<size_t>(i)]?1.:0.);}if(sharedTracks)for(size_t i=0;i<4;++i)if(decks[i].track&&!decks[i].playing){localLoadAt[i]=shared->now();localPreparing[i]=true;publishSharedTrack(i);}};
        shared->controlApplied=[this](const var& event,bool){const auto path=event["path"].toString();
            if(syzygy::crossfaderControlPath(path)){crossfader.apply(path,event["value"]);return;}
            if(syzygy::colorControlPath(path)){fx.color.applyControl(path,event["value"]);applySoundColorFx();return;}
            if(syzygy::fxControlPath(path)){fx.applyControl(path,event["value"]);if(path=="fx.bpm"||path=="fx.automatic")fxGridSent=false;applyFx();return;}
            // Discrete native switches use the preserved immediate bridge; fact time orders authors.
            if(syzygy::quantizationControlPath(path)){decks[static_cast<size_t>(path[4]-'0')].applyQuantization(static_cast<int>(event["value"]));quantizationSaveTimer.startTimer(500);return;}
            if(syzygy::jogModePath(path)){
                const auto i=static_cast<size_t>(path[4]-'0');
                auto& d=decks[i];const bool vinyl=static_cast<double>(event["value"])==1.;
                if(d.vinyl.getToggleState()!=vinyl)d.jog.end(Time::getMillisecondCounterHiRes(),true);
                d.vinyl.setToggleState(vinyl,dontSendNotification);
                if(audioReady&&d.engineReady)engine.send(syzygy::object({{"t","jogmode"},{"deck",static_cast<int>(i)},{"cdj",!vinyl}}));
                return;
            }
            if(syzygy::masterTempoPath(path)){const auto i=static_cast<size_t>(path[4]-'0');const bool on=static_cast<double>(event["value"])>=.5;mt[i].setToggleState(on,dontSendNotification);if(engine.running()&&audioReady&&decks[i].engineReady)engine.send(syzygy::object({{"t","mt"},{"deck",static_cast<int>(i)},{"on",on},{"studio",true}}));return;}
            auto* slider=sharedSlider(path);if(!slider)return;slider->setValue(event["value"],dontSendNotification);
            if(engine.running()&&audioReady){const auto localAt=shared->controlLocalAt(event["at"]);const auto nativeAt=engine.nowNs()+static_cast<int64>((localAt-syzygy::SharedSession::localNow())*1e6);auto cancel=syzygy::mixerParam("strip"+path.substring(2,3),path.substring(4),event["value"]);cancel.getDynamicObject()->setProperty("op","cancel");cancel.getDynamicObject()->setProperty("at_ns",nativeAt);engine.command(cancel);auto ramp=cancel.clone();ramp.getDynamicObject()->setProperty("op","ramp");ramp.getDynamicObject()->setProperty("at_ns",nativeAt+static_cast<int64>(static_cast<double>(event["ramp"])*1e6));engine.command(ramp);}
        };
        shared->deckApplied=[this](int i,const var&,const var&,bool){if(sharedTrackMode())reconcileSharedDeck(static_cast<size_t>(i));};
        shared->jogApplied=[this](int deck){if(sharedTrackMode())applySharedJog(static_cast<size_t>(deck));};
        shared->gridApplied=[this](int deck){if(sharedTrackMode())applySharedGrid(static_cast<size_t>(deck));};
        shared->cuesApplied=[this](int deck){if(sharedTrackMode())applySharedCues(static_cast<size_t>(deck));};
        shared->trackEvent=[this](const var& event){if(sharedTrackMode())sharedTrackEvent(event);};
        shared->changed=[this]{refreshCrossfader();if(sharedTrackMode())for(size_t i=0;i<4;++i)reconcileSharedDeck(i);refreshSyncControls();refreshRoom();if(sharedChanged)sharedChanged();};shared->failed=[this](String message){status.setText("Session: "+message,dontSendNotification);if(roomWindow)roomWindow->panel->showMessage(message);refreshRoom();if(sharedError)sharedError(message);};auto start=config.clone();if(sharedTracks)start.getDynamicObject()->setProperty("transferRoot",tempRoot.getChildFile("shared-transfers").getFullPathName());shared->start(nodeFile(),resources().getChildFile("Network/room-client.mjs"),start);refreshCrossfader();remoteCursors.activate();
    }
    void publishFxControls(auto& controls,const char* waitingMessage){
        if(!sharedTrackMode()||applyingShared)return;
        const auto desired=controls.controlValues();
        const auto hasWinner=[this](const auto& control){return shared->journal.winner(control.first).isObject();};
        if(!std::all_of(desired.begin(),desired.end(),hasWinner)){
            // Undo the rejected UI edit. Keep received winners and use the
            // audio's existing settings until each remaining fact arrives.
            for(const auto& [path,value]:desired){
                const auto winner=shared->journal.winner(path);
                if(winner.isObject())controls.applyControl(path,winner["value"]);
                else if(const auto baseline=roomFxAtStart.find(path);baseline!=roomFxAtStart.end())
                    controls.applyControl(path,baseline->second);
            }
            status.setText(waitingMessage,dontSendNotification);
            return;
        }
        for(const auto& [path,value]:desired)
            if(static_cast<double>(shared->journal.winner(path)["value"])!=value)shared->control(path,value);
    }
    void publishSoundColorFx(){publishFxControls(fx.color,"Wait for shared Color FX state before editing");}
    void applySoundColorFx(){if(!audioReady||!engine.running())return;for(int i=0;i<4;++i)for(const auto& [name,value]:fx.color.controlValues()){const auto node="strip"+String(i),field=name=="scfx.type"?String("colorType"):String("colorParam"),key=node+":"+field;const auto old=fxParameters.find(key);if(old!=fxParameters.end()&&old->second==value)continue;fxParameters[key]=value;auto command=syzygy::mixerParam(node,field,value);if(field=="colorParam"){command.getDynamicObject()->setProperty("op","target");command.getDynamicObject()->setProperty("tau",.01);}engine.command(command);}}
    var sharedColorValues()const{auto* o=new DynamicObject;for(const auto& [path,value]:fx.color.controlValues())o->setProperty(Identifier(path),value);return var(o);}
    void publishSharedFx(){publishFxControls(fx,"Wait for shared FX state before editing");}
    var sharedFxValues()const{auto* o=new DynamicObject;for(const auto& [path,value]:fx.controlValues())o->setProperty(Identifier(path),value);return var(o);}
    void updateAutomaticFxTempo(size_t i,double trackPosition){
        const auto& d=decks[i];
        const auto bpm=d.grid.value.tempoAt(trackPosition)*std::abs(d.playbackRate);
        fx.updateTempo(bpm>0?bpm:120);
    }
    void sendFxGrid(std::optional<double> targetPosition={}){
        const bool inRoom=sharedTrackMode();
        if(!audioReady||(inRoom&&!shared->clock.synced()))return;
        const auto i=static_cast<size_t>(jlimit(0,3,fx.source.getSelectedId()-1));
        const auto& d=decks[i];
        const auto trackPosition=targetPosition?*targetPosition:position(i);
        updateAutomaticFxTempo(i,trackPosition);
        const auto bpm=fx.effectiveBpm();
        const auto bps=bpm/60;
        const auto gridAt=engine.nowNs();
        const auto sessionAt=inRoom?shared->now():0.;
        // Start the new rate at the beat already reached on the native clock.
        double phase=lastFxGrid?lastFxGrid->phaseAt(gridAt):0.;
        if(fx.automatic.getToggleState()&&d.grid.value.bpm>0){
            phase=d.grid.value.beatAt(trackPosition);
        }else if(inRoom){
            const auto manual=shared->journal.winner("fx.bpm"),automatic=shared->journal.winner("fx.automatic");
            const auto origin=std::max(static_cast<double>(manual["at"]),static_cast<double>(automatic["at"]));
            phase=(sessionAt-origin)*1e-3*bps;
        }
        for(int stripIndex=0;stripIndex<4;++stripIndex){const auto node="strip"+String(stripIndex),key=node+":beatMs";const double beatMs=jlimit(50.,3000.,60000/std::max(20.,bpm));if(!fxParameters.count(key)||fxParameters[key]!=beatMs){fxParameters[key]=beatMs;engine.command(syzygy::mixerParam(node,"beatMs",beatMs));}}
        engine.command(syzygy::object({{"t","grid"},{"phase",phase},{"bps",bps},{"at_ns",gridAt}}));
        lastFxGrid=FxGridAnchor{gridAt,phase,bps};
        fxGridObservation=syzygy::object({{"phase",phase},{"bps",bps},{"sessionAt",sessionAt},{"nativeAt",gridAt}});
        lastFxBpm=bpm;lastFxSource=fx.source.getSelectedId();lastFxAutomatic=fx.automatic.getToggleState();fxGridSent=true;
    }
    void applyFx(){const auto i=static_cast<size_t>(jlimit(0,3,fx.source.getSelectedId()-1));updateAutomaticFxTempo(i,decks[i].wave.position);
        if(!audioReady||!engine.running())return;
        const auto sendChanged=[this](String node,String name,double value,bool smoothing=false){const auto key=node+":"+name;const auto old=fxParameters.find(key);if(old!=fxParameters.end()&&old->second==value)return;fxParameters[key]=value;
            auto message=syzygy::mixerParam(node,name,value);if(smoothing){message.getDynamicObject()->setProperty("op","target");message.getDynamicObject()->setProperty("tau",.008);}engine.command(message);};
        for(const auto& [name,value]:std::initializer_list<std::pair<String,double>>{{"fx",fx.effect.getSelectedId()-1},{"beats",syzygy::BeatFx::beatValues[static_cast<size_t>(fx.beats.getSelectedId()-1)]},{"depth",fx.depth.getValue()},{"timeMul",fx.time.getValue()},{"on",fx.on.getToggleState()?1:0},{"fHi",fx.frequency[0].getToggleState()?1:0},{"fMid",fx.frequency[1].getToggleState()?1:0},{"fLow",fx.frequency[2].getToggleState()?1:0},{"desk",2}})sendChanged("fx",name,value);
        const auto smooth=[&](String node,double value){sendChanged(node,"gain",value,true);};
        for(size_t k=0;k<4;++k){const bool selected=fx.assign[k].getToggleState();smooth("dry"+String(static_cast<int>(k)),selected?0:1);smooth("fxSend"+String(static_cast<int>(k)),selected?1:0);}
        smooth("masterDry",fx.assign[4].getToggleState()?0:1);smooth("masterFxSend",fx.assign[4].getToggleState()?1:0);if(!fxGridSent||lastFxSource!=fx.source.getSelectedId()||lastFxAutomatic!=fx.automatic.getToggleState()||std::abs(lastFxBpm-fx.effectiveBpm())>.0001)sendFxGrid();
    }
    void applyMonitoring(){const bool privateCue=routing.getSelectedId()==2
        ||(routing.getSelectedId()==3&&audioReady&&engine.snapshot().channels>=4);
        for(auto& c:channels){c.cue.setEnabled(privateCue);c.cue.setTooltip(privateCue?"Private pre-fader headphones on outputs 3-4":"Choose a four-channel output for private CUE");}
        phonesLevel.setEnabled(privateCue);phonesMix.setEnabled(privateCue);if(!engine.running()||!audioReady)return;
        const auto send=[this](String node,double value){engine.send(syzygy::mixerParam(node,"gain",value));};
        send("monitorGain",master.getValue());send("mainMonGain",1);send("phones",privateCue?phonesLevel.getValue():0);
        const auto angle=phonesMix.getValue()*MathConstants<double>::halfPi;send("phonesCueBlend",std::cos(angle));send("phonesMasterBlend",privateCue?std::sin(angle):0);send("cueMonLevel",0);send("masterCue",0);
        for(size_t i=0;i<4;++i)send("cue"+String(static_cast<int>(i)),privateCue&&channels[i].cue.getToggleState()?1:0);
    }
    Slider* midiChannelKnob(const String& path){
        // Saved MIDI profiles use eqMid; the mixer and room use eqMidHi.
        return sharedSlider(path.endsWith(".eqMid")?path+"Hi":path);
    }
    struct MidiAuxiliaryKnob{Slider* slider=nullptr;const char* group=nullptr;const char* label=nullptr;};
    MidiAuxiliaryKnob midiAuxiliaryKnob(const String& key){
        if(key=="hpa.level")return {&phonesLevel,"Headphones","level"};
        if(key=="hpa.mix")return {&phonesMix,"Headphones","CUE / MIX"};
        if(key=="fx.depth")return {&fx.depth,"Beat FX","depth"};
        if(key=="fx.time")return {&fx.time,"Beat FX","time"};
        if(key=="scfx.param")return {&fx.color.parameter,"Color FX","parameter"};
        return {};
    }
    void ensureMidiPanel(){if(!midiWindow){struct MidiWindow:DocumentWindow{MidiWindow():DocumentWindow("OpenBooth / MIDI mappings",Colour(0xff101113),DocumentWindow::closeButton){setUsingNativeTitleBar(true);}void closeButtonPressed()override{
                if(auto* panel=dynamic_cast<syzygy::MidiPanel*>(getContentComponent()))panel->stopMonitoring();
                setVisible(false);
            }};
            midiWindow=std::make_unique<MidiWindow>();midiPanel=new syzygy::MidiPanel();midiPanel->setLookAndFeel(&skin);midiPanel->pickControl=[this]{beginMidiPick();};midiPanel->router.emit=[this](const syzygy::MidiRouter::Event& event){midiAction(event);};
            midiPanel->router.pickupPosition=[this](const String& target){
                if(target=="control:master.gain")
                    return (master.getValue()-master.getMinimum())/(master.getMaximum()-master.getMinimum());
                if(target=="mx@djm-a9:xf.pos")return crossfader.position.getValue();
                const auto key=target.substring(10);
                if(auto* knob=midiAuxiliaryKnob(key).slider)
                    return (knob->getValue()-knob->getMinimum())/(knob->getMaximum()-knob->getMinimum());
                if(auto* knob=midiChannelKnob(key))return knob->getValue();
                auto& fader=rate[static_cast<size_t>(target[1]-'0')];
                return fader.valueToProportionOfLength(fader.getValue());
            };
            midiWindow->setLookAndFeel(&skin);
            midiWindow->setContentOwned(midiPanel,true);
            const auto bounds=fittedWindowBounds(getParentMonitorArea(),windowFrame(*midiWindow),{900,570});
            if(!bounds.isEmpty())midiWindow->setBounds(bounds);
        }}
    void showMidi(){
        ensureMidiPanel();
        const auto workArea=midiWindow->getParentMonitorArea();
        const auto frame=windowFrame(*midiWindow);
        if(!workArea.contains(frame.addedTo(midiWindow->getBounds()))){
            const auto bounds=fittedWindowBounds(workArea,frame,{900,570});
            if(!bounds.isEmpty())midiWindow->setBounds(bounds);
        }
        themeWindow(*midiWindow,skin);midiWindow->setVisible(true);
        midiWindow->toFront(true);
    }
    void beginMidiPick(bool show=true){midiPicker.entries.clear();midiPicker.navigation={&layoutButton,&deckFocus,&deckPair,&fxButton,&libraryButton};const auto add=[this](Component& c,const String& target){
        const auto* mapping=syzygy::MidiRouter::target(target);
        midiPicker.entries.push_back({&c,target,mapping?mapping->label:String{}});
    };
        for(size_t i=0;i<4;++i){auto& d=decks[i];auto& c=channels[i];midiPicker.navigation.push_back(&d.deckPanel);const auto deck="d"+String(static_cast<int>(i))+"@cdj-3000x:";const auto strip="mx@djm-a9:ch"+String(static_cast<int>(i))+".";add(d.syncButton,deck+"sync");add(d.masterButton,deck+"master");
            add(d.play,deck+"play");add(d.cueButton,deck+"cue");add(d.quantize,deck+"quantize");add(d.quantizeDivision,"midi:d"+String(static_cast<int>(i))+".quantize-division");add(mt[i],deck+"mastertempo");add(rate[i],deck+"tempo");add(tempoRange[i],deck+"temporange");add(tempoReset[i],deck+"temporeset");add(d.loop,deck+"reloop");add(d.loopHalf,"midi:d"+String(static_cast<int>(i))+".loop-half");add(d.loopTwice,"midi:d"+String(static_cast<int>(i))+".loop-double");add(d.minus,deck+"nudgeback");add(d.plus,deck+"nudgefwd");add(d.vinyl,deck+"jogmode/toggle");add(d.wave,deck+"jogtop");add(d.jumpBack,deck+"beatjumpl");add(d.jumpForward,deck+"beatjumpr");add(d.edit,deck+"screen/view=grid");add(d.grid.earlier,deck+"screen/grid=back");add(d.grid.later,deck+"screen/grid=forward");add(d.grid.reset,deck+"screen/grid=reset");
            add(d.loopA,deck+"beatloop4");
            add(d.loopB,deck+"beatloop8");
            const auto localTarget="midi:d"+String(static_cast<int>(i))+".";

            add(d.autoLoop,localTarget+"auto-loop");add(d.loopSize,localTarget+"loop-size");
            add(d.jumpSize,localTarget+"jump-size");
            for(size_t h=0;h<8;++h)add(d.hot[h],deck+"hotcue"+String(static_cast<int>(h)));
            add(c.trim,strip+"trim");add(c.hi,strip+"eqHi");add(c.mid,strip+"eqMid");add(c.low,strip+"eqLo");add(c.filter,strip+"color");add(c.fader,strip+"fader");add(c.cue,strip+"cue");}
        add(library.table,"midi:library.step");add(library.load,"midi:library.load");
        add(master,"control:master.gain");add(phonesLevel,"mx@djm-a9:hpa.level");add(phonesMix,"mx@djm-a9:hpa.mix");add(fx.effect,"mx@djm-a9:fx.select");add(fx.on,"mx@djm-a9:fx.onoff");add(fx.time,"mx@djm-a9:fx.time");add(fx.depth,"mx@djm-a9:fx.depth");add(fx.earlier,"mx@djm-a9:fx.beatl");add(fx.later,"mx@djm-a9:fx.beatr");add(fx.automatic,"mx@djm-a9:fx.autotap");add(fx.tap,"mx@djm-a9:fx.tap");
        for(size_t i=0;i<5;++i)add(fx.assign[i],i==4?"mx@djm-a9:fx.mst":"mx@djm-a9:fx.ch"+String(static_cast<int>(i)));
        add(fx.color.parameter,"mx@djm-a9:scfx.param");for(size_t i=0;i<fx.color.select.size();++i)add(fx.color.select[i],"mx@djm-a9:scfx."+String(syzygy::colorControlNames[i]));
        add(fx.frequency[0],"mx@djm-a9:fx.freqHi");add(fx.frequency[1],"mx@djm-a9:fx.freqMid");add(fx.frequency[2],"mx@djm-a9:fx.freqLow");
        if constexpr(syzygy::EngineFileHost::sourceOnly){
            add(crossfader.position,"mx@djm-a9:xf.pos");
            add(crossfader.curve,"mx@djm-a9:xf.curve");
            for(size_t i=0;i<crossfader.routes.size();++i)add(crossfader.routes[i],"mx@djm-a9:"+crossfader.routePath(i));
        }
        if(!show)return;if(midiWindow)midiWindow->closeButtonPressed();midiPicker.setBounds(getLocalBounds());midiPicker.hovered=-1;midiPicker.setVisible(true);midiPicker.toFront(true);midiPicker.grabKeyboardFocus();midiPicker.repaint();
    }
    void midiAction(const syzygy::MidiRouter::Event& e){const bool down=e.kind=="down",up=e.kind=="up",state=e.kind=="state";const auto axis=[&](Slider& s){if(e.kind=="abs")s.setValue(s.getMinimum()+e.value*(s.getMaximum()-s.getMinimum()),sendNotificationSync);else if(e.kind=="rel")s.setValue(s.getValue()+e.value*(s.getMaximum()-s.getMinimum())*.01,sendNotificationSync);};
        const auto showPickup=[&](const String& name,const String& control){
            const auto hint=name+" | Match the hardware "+control+" to take over";
            if(e.kind=="pickup")status.setText(hint,dontSendNotification);
            else if(e.kind=="pickup-complete"&&status.getText()==hint)
                status.setText(name+" | Hardware "+control+" active",dontSendNotification);
        };
        const auto toggle=[&](Button& b){if(down){b.setToggleState(!b.getToggleState(),dontSendNotification);if(b.onClick)b.onClick();}};
        const auto applySwitch=[&](Button& b){
            if(!state){toggle(b);return;}
            const bool desired=e.value!=0;
            if(b.getToggleState()!=desired){b.setToggleState(desired,dontSendNotification);if(b.onClick)b.onClick();}
        };
        if(e.target=="control:master.gain"){axis(master);showPickup("Master","level");return;}
        if(e.target=="midi:library.step"){
            if(e.kind=="rel"&&library.isVisible())library.stepSelection(e.value);
            return;
        }
        if(e.target=="midi:library.load"){
            if(down&&library.isVisible())library.loadSelected();
            return;
        }
        if(e.target.startsWith("d")&&e.target.contains("@cdj-3000x:")){const int i=e.target.substring(1,2).getIntValue();if(i<0||i>3)return;auto& d=decks[static_cast<size_t>(i)];const auto key=e.target.fromFirstOccurrenceOf(":",false,false);
            if(key=="jog/touch"){
                auto& touched=midiJogTouch[static_cast<size_t>(i)];
                if(up){
                    touched=false;
                    midiGridAt[static_cast<size_t>(i)]=0;
                    if(d.jog.external())d.jog.end(Time::getMillisecondCounterHiRes(),true);
                }else if(down){
                    if(d.gridOpen||d.loopAdjust)touched=true;
                    else if(d.engineReady){
                        touched=true;
                        d.jog.input(0,d.vinyl.getToggleState(),Time::getMillisecondCounterHiRes(),true);
                    }
                }
                return;
            }
            if(key=="jog"||key=="jogtop"){
                auto& last=midiGridAt[static_cast<size_t>(i)];
                if(up){
                    last=0;
                    if(d.jog.external())d.jog.end(Time::getMillisecondCounterHiRes(),true);
                    return;
                }
                if(e.kind!="rel"&&e.kind!="speed")return;
                const auto now=Time::getMillisecondCounterHiRes();
                if(d.gridOpen||d.loopAdjust){
                    const bool first=last==0||now-last>300;
                    const auto dt=last?jlimit(.001,.1,(now-last)/1000):.016;
                    const auto delta=e.kind=="rel"?e.value*.001:e.value*.2*dt;
                    last=now;
                    if(d.loopAdjust)d.adjustBoundary((d.loopAdjust==1?d.wave.loopStart:d.wave.loopEnd)+delta);
                    else {
                        if(first)d.grid.remember();
                        d.grid.value.origin+=delta;
                        for(auto& beat:d.grid.value.beats)beat+=delta;
                        if(sharedTrackMode()){
                            ScopedValueSetter<bool> setting(d.settingGrid,true);
                            d.grid.notify();
                            if(d.onGridLiveEdit)d.onGridLiveEdit();
                        }else d.grid.notify();
                    }
                }else if(d.engineReady){
                    const auto hand=e.kind=="speed"?e.value:jlimit(-6.,6.,e.value)*.1;
                    d.jog.input(hand,key=="jogtop"&&d.vinyl.getToggleState(),now,midiJogTouch[static_cast<size_t>(i)]);
                }
                return;
            }
            if(key=="nudgeback"||key=="nudgefwd"){d.nudge(key=="nudgeback"?-1:1,down);return;}
            if(key=="tempo"){
                auto& fader=rate[static_cast<size_t>(i)];
                if(e.kind=="abs")fader.moveToPosition(e.value);
                else if(e.kind=="rel")fader.adjust(e.value*.0005);
                else showPickup("Deck "+String::charToString(static_cast<juce_wchar>('A'+i)),"pitch fader");
                return;
            }
            if(key=="cue"){if(down||up)d.cuePress(down);return;}
            if(!down)return;if(key=="sync")toggle(d.syncButton);else if(key=="master")d.masterButton.onClick();else if(key=="play")d.play.onClick();else if(key=="temporeset")tempoReset[static_cast<size_t>(i)].onClick();else if(key=="temporange")tempoRange[static_cast<size_t>(i)].onClick();else if(key=="mastertempo")toggle(mt[static_cast<size_t>(i)]);else if(key=="quantize")toggle(d.quantize);
            else if(key=="jogmode/toggle")toggle(d.vinyl);else if(key=="loopin")d.manualIn();else if(key=="loopout")d.manualOut();else if(key=="reloop")d.reloop();else if(key=="beatloop4"||key=="beatloop8")d.dedicatedBeatLoop(key=="beatloop8");
            else if(key.startsWith("screen/loop=")){
                for(const auto& size:syzygy::beatLoopSizes)if(key==size.midiAction){d.chooseBeatLoop(size.beats);break;}
            }
            else if(key=="beatjumpl"||key=="beatjumpr")d.beatJump(key=="beatjumpl"?-1:1);
            else if(key.startsWith("screen/jump=")){
                const auto amount=key.fromFirstOccurrenceOf("=",false,false);
                const bool backwards=amount.startsWithChar('-');
                const auto value=backwards?amount.substring(1):amount;
                for(const auto& size:syzygy::beatJumpSizes)
                    if(value==size.argument){d.beatJumpBy(backwards?-size.beats:size.beats);break;}
            }
            else if(key=="screen/view=grid")d.edit.onClick();else if(key=="screen/grid=back")d.grid.earlier.onClick();else if(key=="screen/grid=forward")d.grid.later.onClick();else if(key=="screen/grid=reset")d.grid.reset.onClick();
            else if(key.startsWith("hotcue")){const int slot=key.substring(6).getIntValue();if(slot>=0&&slot<8)d.activateHot(static_cast<size_t>(slot));}return;}
        if(e.target.startsWith("midi:d")){const auto i=static_cast<size_t>(e.target.substring(6,7).getIntValue());if(i>=4)return;auto& d=decks[i];const auto key=e.target.fromFirstOccurrenceOf(".",false,false);
            if(key=="browse"){if(down&&d.onUsb)d.onUsb();return;}
            if(key=="quantize-division"){const int id=e.kind=="rel"?d.quantizeDivision.getSelectedId()+static_cast<int>(e.value):1+static_cast<int>(std::round(e.value*5));d.quantizeDivision.setSelectedId(jlimit(1,6,id),sendNotificationSync);return;}
            if(key=="jump-size"&&e.kind=="rel"){
                auto& remainder=jumpEncoderRemainder[i];
                remainder+=e.value;
                const auto whole=std::trunc(remainder);
                remainder-=whole;
                const int count=d.jumpSize.getNumItems();
                const int steps=static_cast<int>(jlimit(-static_cast<double>(count),static_cast<double>(count),whole));
                if(steps!=0)d.jumpSize.setSelectedId(jlimit(1,count,d.jumpSize.getSelectedId()+steps),sendNotificationSync);
                return;
            }
            if(key=="cue-set"&&down)d.setCueAtPlayhead();else if(key=="auto-loop"&&down)d.toggleLoop();else if(key=="loop-half"&&down)d.resizeLoop(.5);else if(key=="loop-double"&&down)d.resizeLoop(2);else if(key=="loop-size"&&e.kind=="rel"){
                auto& remainder=loopEncoderRemainder[i];
                remainder+=e.value;
                const auto whole=std::trunc(remainder);
                remainder-=whole;
                const auto steps=jlimit(-16.,16.,whole);
                if(steps!=0)d.resizeLoop(std::exp2(steps));
            }
            return;
        }
        if(!e.target.startsWith("mx@djm-a9:"))return;const auto key=e.target.substring(10);
        if(syzygy::crossfaderControlPath(key)){
            if constexpr(syzygy::EngineFileHost::sourceOnly){
                if(!crossfader.isEnabled())return;
                if(key=="xf.pos"){
                    axis(crossfader.position);
                    showPickup("Mixer","crossfader");
                }
                else if(e.kind=="abs"&&std::isfinite(e.value)){
                    auto& menu=key=="xf.curve"?crossfader.curve:crossfader.routes[static_cast<size_t>(key[2]-'0')];
                    menu.setSelectedId(1+roundToInt(jlimit(0.,1.,e.value)*2),sendNotificationSync);
                }
            }
            return;
        }
        if(key.startsWith("ch")){const auto i=static_cast<size_t>(key.substring(2,3).getIntValue());if(i>=4)return;auto& c=channels[i];const auto control=key.fromFirstOccurrenceOf(".",false,false);
            if(auto* knob=midiChannelKnob(key)){
                if(e.kind=="abs"||e.kind=="rel")axis(*knob);
                else{
                    const auto label=control=="trim"?"trim":control=="eqHi"?"high EQ":
                                     control=="eqMid"?"mid EQ":control=="eqLo"?"low EQ":
                                     control=="color"?"Color FX":"level";
                    showPickup("Channel "+String(static_cast<int>(i)+1),label);
                }
            }else if(control=="cue"&&c.cue.isEnabled())applySwitch(c.cue);
            return;
        }
        if(const auto knob=midiAuxiliaryKnob(key);knob.slider){
            axis(*knob.slider);
            showPickup(knob.group,knob.label);
            return;
        }
        if(key.startsWith("scfx.")&&(down||state)){
            for(size_t i=0;i<syzygy::colorControlNames.size();++i){
                if(key!="scfx."+String(syzygy::colorControlNames[i]))continue;
                const bool selected=fx.color.selectedType==static_cast<int>(i);
                if(down||selected!=(e.value!=0))fx.color.choose(static_cast<int>(i));
                break;
            }
            return;
        }
        if(key=="fx.select"){
            if(e.kind=="abs")fx.effect.setSelectedId(jlimit(1,17,1+static_cast<int>(std::round(e.value*16))),sendNotificationSync);
            else if(e.kind=="rel")fx.effect.stepEncoder(e.value);
        }
        else if(key=="fx.freqHi")applySwitch(fx.frequency[0]);
        else if(key=="fx.freqMid")applySwitch(fx.frequency[1]);
        else if(key=="fx.freqLow")applySwitch(fx.frequency[2]);
        else if(down&&key.startsWith("fx.effect.")){
            fx.effect.setSelectedId(1+key.fromLastOccurrenceOf(".",false,false).getIntValue(),sendNotificationSync);
        }else if(down&&key.startsWith("fx.route.")){
            const int channel=key.fromLastOccurrenceOf(".",false,false).getIntValue();
            if(channel>=0&&channel<5){
                for(int i=0;i<5;++i)fx.assign[static_cast<size_t>(i)].setToggleState(i==channel,dontSendNotification);
                fx.assign[static_cast<size_t>(channel)].onClick();
            }
        }
        else if(down){if(key=="fx.onoff")toggle(fx.on);else if(key=="fx.beatl")fx.earlier.onClick();else if(key=="fx.beatr")fx.later.onClick();else if(key=="fx.tap")fx.tap.onClick();else if(key=="fx.autotap")toggle(fx.automatic);else if(key.startsWith("fx.ch")){const int i=key.substring(5).getIntValue();if(i>=0&&i<4)toggle(fx.assign[static_cast<size_t>(i)]);}else if(key=="fx.mst")toggle(fx.assign[4]);}
    }
    void queueAudioPreferences(){
        saves.addJob(new Job([choice=audioPreferences,safe=Component::SafePointer<Booth>(this)]{
            try{syzygy::saveAudioPreferences(choice);}
            catch(const std::exception& e){
                const String error=e.what();
                MessageManager::callAsync([safe,error]{if(safe&&!safe->closing->load())safe->status.setText(error,dontSendNotification);});
            }
        }),true);
    }
    void updateOutputChoices(){
        outputDevice.clear(dontSendNotification);
        outputDevice.addItem("Default system output",1);
        for(int i=0;i<outputNames.size();++i)outputDevice.addItem(outputNames[i],i+2);
        const int savedIndex=outputNames.indexOf(audioPreferences.device);
        outputChoiceAvailable=audioPreferences.device.isEmpty()||savedIndex>=0;
        if(outputChoiceAvailable){
            outputDevice.setSelectedId(audioPreferences.device.isEmpty()?1:savedIndex+2,dontSendNotification);
        }else{
            const int unavailableId=outputNames.size()+2;
            outputDevice.addItem("Unavailable: "+audioPreferences.device,unavailableId);
            outputDevice.setSelectedId(unavailableId,dontSendNotification);
        }
    }
    void scanOutputs(bool openWhenReady=false){
        startAudioAfterScan|=openWhenReady;
        if(scanningOutputs){refreshAudioSummary();return;}
        scanningOutputs=true;
        refreshDevice.setButtonText("Refreshing...");
        refreshAudioSummary();
        // A stalled library read must not delay recovering an audio output.
        outputScanJobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),scan=outputScannerForTest]{
           #if defined(SYZYGY_SOURCE_ONLY)
            const auto names=scan?scan():syzygy::LiveEngine::sourceDeviceNames();
           #else
            const auto names=scan?scan():syzygy::outputDevices();
           #endif
            MessageManager::callAsync([safe,names]{
                if(!safe||safe->closing->load())return;
                safe->outputNames=names;
                safe->updateOutputChoices();
                safe->scanningOutputs=false;
                safe->refreshDevice.setButtonText("Refresh devices");
                if(std::exchange(safe->startAudioAfterScan,false))safe->openAudio();
                safe->refreshAudioSummary();
            });
        }),true);
    }
   #if defined(SYZYGY_SOURCE_ONLY)
    bool startSourceSoftware(bool testRoom=false,bool measuredCallback=false){
        ++audioEpoch;
        engine.startSourceSoftware(testRoom,measuredCallback);
        audioStarted=Time::getMillisecondCounterHiRes();
        startTimerHz(60);
        return true;
    }
   #endif
    void startSimulation(const File& output,int simulatedChannels=2,bool clocked=false){++audioEpoch;engine.start(nodeFile(),true,{resources().getChildFile("live-stub.cjs").getFullPathName(),output.getFullPathName(),String(simulatedChannels),clocked?"clocked":""});audioStarted=Time::getMillisecondCounterHiRes();startTimerHz(60);}
    void startMutedCheck(){++audioEpoch;silentLiveCheck=true;engine.observeTap(true);engine.start(engineFile());audioStarted=Time::getMillisecondCounterHiRes();startTimerHz(60);}
    void timerCallback()override{if(shared)shared->clock.audioLive=std::any_of(decks.begin(),decks.end(),[](const Deck& d){return d.playing;});const auto s=engine.snapshot();if(!s.error.isEmpty()){const auto error=s.error;if(recording||(recordOpening&&!recordStopRequested)){recordingSourceInterrupted=true;engine.recorder.sourceFailed();}stopAudio();showAudioOutputFailure(error);return;}
        if(!audioReady&&Time::getMillisecondCounterHiRes()-audioStarted>6000){stopAudio();showAudioOutputFailure("Native audio did not answer within six seconds");return;}
        if(s.ready&&!audioReady){if(routing.getSelectedId()==2&&s.channels<4){stopAudio();showAudioOutputFailure("Private CUE requires at least four output channels; this endpoint exposes "+String(s.channels)+". Choose Stereo output or a capable output device.");return;}
            fxParameters.clear();fxGridSent=false;lastFxGrid.reset();audioReady=true;refreshAudioSummary();refreshRecordingStatus();outputDevice.setEnabled(false);routing.setEnabled(false);refreshDevice.setEnabled(false);status.setText("Native output: "+s.device,dontSendNotification);
            if(silentLiveCheck)engine.send(syzygy::object({{"t","mute"},{"on",true}}));
            for(const auto* node:{"hold","mainOut","masterDry","monitorGain","talkOver"})engine.send(syzygy::object({{"t","param"},{"node",node},{"name","gain"},{"op","value"},{"value",silentLiveCheck&&(String(node)=="hold"||String(node)=="mainOut")?0:1}}));
            // Live channel strips default to closed faders. Deck gain alone
            // cannot pass audio through them (finite --offline bypasses strips).
            engine.send(syzygy::object({{"t","route"},{"deckChannel",Array<var>{0,1,2,3}},{"outChannels",routing.getSelectedId()==2?4:2},{"pedals",false},{"a9",false},{"m1",false}}));
            for(size_t i=0;i<4;++i)applyChannel(i);applyMonitoring();applyFx();refreshCrossfader(true);
            // Silent checks keep hold AND mainOut at zero, while allowing the
            // pre-output programme tap to prove the live graph carries audio.
            engine.send(syzygy::object({{"t","mute"},{"on",false}}));for(size_t i=0;i<4;++i)upload(i);}
        if(recording&&engine.recorder.failed())finishRecording();tickSoloSync();tickAudioPlays();for(size_t i=0;i<4;++i)installPendingAnalysis(i);refreshSyncControls();
        for(size_t i=0;i<4;++i){
            channels[i].meter.update(s.channelPeaks[i]);
            auto& input=channels[i].inputSignal;
            input.update(syzygy::EngineFileHost::sourceOnly?s.channelInputs[i]:s.channelPeaks[i]);
            syzygy::applyKnobSignal(channels[i].fader,input);
        }
        masterMeter.update(syzygy::EngineFileHost::sourceOnly?s.mainsPeak:s.peak*master.getValue());
        masterInputSignal.update(syzygy::EngineFileHost::sourceOnly?s.programmePeak:s.peak);
        syzygy::applyKnobSignal(master,masterInputSignal);
        bool moving=false;const auto nowMs=Time::getMillisecondCounterHiRes();
        const auto deckMoving=[this,nowMs](size_t i){
            const auto& d=decks[i];
            return d.engineReady&&(d.playing||sharedJogBusy(i)||d.jog.active()||nowMs<d.jogDisplayUntil);
        };
        for(size_t i=0;i<4;++i){
            auto& d=decks[i];
            d.jog.tick(nowMs);
            if(!deckMoving(i))continue;
            moving=true;
            updateDeckPlayhead(i);
            stopDeckAtTrackEnd(i);
        }
        if(sharedTrackMode()&&!shared->clock.synced())fxGridSent=false;
        if(audioReady){const auto i=static_cast<size_t>(jlimit(0,3,fx.source.getSelectedId()-1));updateAutomaticFxTempo(i,decks[i].wave.position);if(!fxGridSent||std::abs(lastFxBpm-fx.effectiveBpm())>.0001)sendFxGrid();}
        if(sharedTrackMode())for(size_t i=0;i<4;++i)applySharedTransport(i);
        tickSharedGrid();if(std::any_of(pendingSharedGrids.begin(),pendingSharedGrids.end(),[](const auto& p){return p.has_value();}))moving=true;
        tickSharedJog();
        tickSharedServo();
        if(!sharedTrackMode())for(size_t i=0;i<4;++i)moving|=soloTimeline.pending(static_cast<int>(i),engine.nowNs()*1e-6).has_value()||!soloLoopStages[i].empty();
        moving|=std::any_of(pendingAudioPlays.begin(),pendingAudioPlays.end(),[](const auto& p){return p.has_value();});
        if(audioReady){
            // A scheduled peer launch may become active in this tick, after
            // positions were updated. Use the new state before choosing idle.
            for(size_t i=0;i<decks.size();++i){const bool active=deckMoving(i);decks[i].wave.setMoving(active);moving|=active;}
            const int interval=moving?16:250;
            if(getTimerInterval()!=interval)startTimer(interval);
        }
    }
    File recordingDestination()const{
        return recordingFolder==File{}?File::getSpecialLocation(File::userDocumentsDirectory).getChildFile("Syzygy Recordings"):recordingFolder;
    }
    bool setRecordingFolder(const File& folder){
        if(recordOpening||recording||recordFinalizing||recordRecovering)return false;
        recordingFolder=folder;
        refreshRecordingStatus();
        saves.addJob(new Job([folder,safe=Component::SafePointer<Booth>(this)]{
            try{syzygy::saveRecordingFolder(folder);}
            catch(const std::exception& e){
                const String error=e.what();
                MessageManager::callAsync([safe,error]{if(safe&&!safe->closing->load())safe->status.setText(error,dontSendNotification);});
            }
        }),true);
        return true;
    }
    void showRecording(){
        if(!recordingWindow){
            recordingWindow=std::make_unique<syzygy::RecordingWindow>();
            recordingWindow->setLookAndFeel(&skin);
            recordingWindow->panel->chooseFolder.onClick=[this]{
                recordingFolderChooser=std::make_unique<FileChooser>("Choose a folder for new recordings",recordingDestination());
                recordingFolderChooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectDirectories,
                    [safe=Component::SafePointer<Booth>(this)](const FileChooser& picker){
                        if(safe&&!safe->closing->load()&&picker.getResult()!=File{})safe->setRecordingFolder(picker.getResult());
                    });
            };
            recordingWindow->panel->resetFolder.onClick=[this]{setRecordingFolder({});};
            recordingWindow->panel->recover.onClick=[this]{
                recordingRecoveryChooser=std::make_unique<FileChooser>("Select an interrupted OpenBooth recording",recordingDestination(),"*.wav");
                recordingRecoveryChooser->launchAsync(FileBrowserComponent::openMode|FileBrowserComponent::canSelectFiles,
                    [safe=Component::SafePointer<Booth>(this)](const FileChooser& picker){
                        if(safe&&!safe->closing->load()&&picker.getResult()!=File{})safe->recoverRecording(picker.getResult());
                    });
            };
        }
        refreshRecordingStatus();
        themeWindow(*recordingWindow,skin);recordingWindow->setVisible(true);
        recordingWindow->toFront(true);
    }
    void refreshRecordingStatus(){
        const bool cancelling=recordOpening&&recordStopRequested;
        recordButton.setButtonText(recordFinalizing||cancelling?"SAVING...":recordOpening?"CANCEL REC":recording?"STOP REC":"REC");
        recordButton.setEnabled(audioReady&&!recordFinalizing&&!recordRecovering&&!cancelling);
        const auto outcome=lastRecordingReport["status"].toString();
        const bool failed=outcome=="FAIL"||outcome=="RECOVERY_FAILED";
        const auto missingFrames=static_cast<int64>(lastRecordingReport["missingDeclaredFrames"]);
        const bool partialRecovery=outcome=="RECOVERED"&&missingFrames>0;
        if(!recordingWindow)return;
        auto& panel=*recordingWindow->panel;
        panel.updateFolder(recordingDestination(),recordingFolder!=File{},recordOpening||recording||recordFinalizing||recordRecovering);
        if(recordRecovering){
            panel.update("Recovering recording","Checking the programme WAV and preparing a separate copy.",{},false,false);
        }else if(outcome=="RECOVERED"){
            const auto frames=static_cast<int64>(lastRecordingReport["frames"]);
            const double seconds=frames/static_cast<double>(lastRecordingReport["rate"]);
            auto detail=String(seconds,2)+" s of stereo programme. The original is unchanged.";
            if(partialRecovery)
                detail<<"\n"<<missingFrames<<(missingFrames==1?" frame is":" frames are")<<" missing from the declared WAV length.";
            panel.update(partialRecovery?"Recovered partial WAV":"Recovered copy",detail,
                         recordingFile,recordingResultFileAvailable,partialRecovery);
        }else if(outcome=="UNCHANGED"){
            panel.update("WAV header is current","The WAV already declares the complete frames on disk.",
                         recordingFile,recordingResultFileAvailable,false);
        }else if(outcome=="RECOVERY_FAILED"){
            panel.update("Could not recover WAV",lastRecordingReport["error"].toString(),
                         recordingFile,recordingResultFileAvailable,true);
        }else if(failed){
            const bool openingFailed=static_cast<bool>(lastRecordingReport["openingFailed"]);
            auto explanation=lastRecordingReport["error"].toString();
            if(openingFailed&&recordingResultFileAvailable)
                explanation<<"\nThe previous WAV is shown below.";
            if(!openingFailed&&lastRecordingReport["lossCountKnown"]==var(false))
                explanation<<"\nTotal audio loss is unknown.";
            panel.update(openingFailed?"Recording could not start":"Incomplete take",
                explanation,recordingFile,recordingResultFileAvailable,true);
        }else if(outcome=="PASS"&&lastRecordingReport["cancelledBeforeAudio"]==var(true)){
            panel.update("Recording cancelled","No programme audio was recorded.",
                         recordingFile,recordingResultFileAvailable,false);
        }else if(outcome=="PASS"){
            const auto frames=static_cast<int64>(lastRecordingReport["writtenFrames"]);
            const double duration=recordingRate>0?frames/recordingRate:0;
            const auto seconds=static_cast<int64>(duration);
            const auto length=duration<10?String(duration,2)+" s":String(seconds/60)+":"+String(seconds%60).paddedLeft('0',2);
            panel.update(frames>0?"Take saved":"Empty take saved",
                "Stereo programme WAV  /  "+length,recordingFile,recordingResultFileAvailable,false);
        }else if(recordOpening||recording||recordFinalizing){
            panel.update(cancelling?"Cancelling recording":recordOpening?"Opening recording":recordFinalizing?"Saving take":"Recording",
                "Stereo programme WAV",recordOpening?File{}:recordingFile,false,false);
        }else{
            panel.update("No take yet","Start audio and press REC to record the stereo programme.",{},false,false);
        }
    }
    void recoverRecording(const File& source){
        if(recordOpening||recording||recordFinalizing||recordRecovering)return;
        recordRecovering=true;
        refreshRecordingStatus();
        recordingJobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),source,closing=closing]{
            var report;
            try{report=syzygy::recordingRecovery::recover(source,*closing);}
            catch(const std::exception& error){report=syzygy::object({{"status","RECOVERY_FAILED"},{"error",String(error.what())}});}
            MessageManager::callAsync([safe,report,source]{
                if(!safe||safe->closing->load())return;
                safe->recordRecovering=false;
                safe->lastRecordingReport=report;
                safe->recordingFile=report["status"].toString()=="RECOVERED"?File(report["file"].toString()):source;
                safe->recordingResultFileAvailable=safe->recordingFile.existsAsFile();
                safe->refreshRecordingStatus();
            });
        }),true);
    }
    void startRecording(File destination={}){if(!audioReady||recording||recordOpening||recordFinalizing||recordRecovering){status.setText("Start audio before recording; wait for any file to finish saving",dontSendNotification);return;}
        const auto stem=destination==File{}?"OpenBooth-"+Time::getCurrentTime().formatted("%Y-%m-%d_%H-%M-%S"):String{};
        recordOpening=true;recordStopRequested=false;recordingSourceInterrupted=false;
        recordingRate=engine.snapshot().rate;
        lastRecordingReport=var{};refreshRecordingStatus();
        recordingJobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),destination,folder=recordingDestination(),stem,rate=recordingRate,outputEpoch=audioEpoch]{
            String error;
            auto take=destination;
            if(!safe)return;
            try{
                constexpr auto deferred=syzygy::ProgrammeRecorder::StartInput::deferred;
                if(take!=File{})safe->engine.recorder.start(take,rate,deferred);
                else take=safe->engine.recorder.startUnique(folder,stem,rate,deferred);
            }catch(const std::exception& e){error=e.what();}
            MessageManager::callAsync([safe,error,take,outputEpoch]{if(!safe||safe->closing->load())return;safe->recordOpening=false;if(!error.isEmpty()){
                safe->lastRecordingReport=syzygy::object({{"status","FAIL"},{"error",error},{"openingFailed",true}});
                safe->status.setText("Recording failed: "+error,dontSendNotification);safe->refreshRecordingStatus();return;}
                safe->recordingFile=take;
                safe->recordingResultFileAvailable=false;
                safe->recording=true;
                if(safe->recordingSourceInterrupted
                    ||(safe->audioEpoch==outputEpoch&&!safe->recordStopRequested&&!safe->engine.snapshot().error.isEmpty()))
                    safe->engine.recorder.sourceFailedBeforeInput();
                if(safe->recordStopRequested||!safe->audioReady||safe->audioEpoch!=outputEpoch||!safe->engine.recorder.beginInput()){
                    safe->finishRecording();
                    return;
                }
                safe->status.setText("Recording programme: "+safe->recordingFile.getFullPathName(),dontSendNotification);safe->refreshRecordingStatus();});}),true);
    }
    void finishRecording(){
        if(recordOpening){
            recordStopRequested=true;
            refreshRecordingStatus();
            return;
        }
        if(!recording||recordFinalizing)return;
        engine.recorder.endInput();
        recording=false;
        recordFinalizing=true;
        refreshRecordingStatus();
        const auto file=recordingFile;
        const bool cancelledOpening=recordStopRequested;
        recordingJobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),file,rate=recordingRate,cancelledOpening]{
            if(!safe)return;
            safe->engine.recorder.stop();
            auto result=safe->engine.recorder.report();
            const bool hasFile=file.existsAsFile();
            if(result["status"]==var("PASS")){
                const auto frames=static_cast<int64>(result["writtenFrames"]);
                if(!hasFile||!syzygy::recordingWave::verifyFinalizedFile(file,rate,frames)){
                    auto* report=result.getDynamicObject();
                    report->setProperty("status","FAIL");
                    report->setProperty("error",hasFile?"Final WAV header or length could not be verified":"Recording file is unavailable at the destination");
                    report->setProperty("takeIncomplete",true);
                    report->setProperty("lossCountKnown",false);
                }
            }
            const bool saved=result["status"]==var("PASS");
            const bool cancelled=saved&&cancelledOpening&&static_cast<int64>(result["writtenFrames"])==0;
            if(cancelled)result.getDynamicObject()->setProperty("cancelledBeforeAudio",true);
            MessageManager::callAsync([safe,file,result,hasFile,saved,cancelled]{
                if(!safe||safe->closing->load())return;
                safe->lastRecordingReport=result;
                safe->recordingResultFileAvailable=hasFile;
                safe->recordFinalizing=false;
                const auto path=file.getFullPathName();
                safe->status.setText(cancelled?"Recording cancelled":saved?"Saved programme: "+path:
                    "Recording incomplete: "+result["error"].toString()+" | "+path,dontSendNotification);
                safe->status.setTooltip(path);
                safe->refreshRecordingStatus();
            });
        }),true);
    }
    void renderProgramme(File requestedOutput={}) {
        Array<var> records,events;
        std::vector<std::shared_ptr<Track>> retained;
        for(size_t i=0;i<4;++i)if(const auto& t=decks[i].track){
            retained.push_back(t);
            const int deck=static_cast<int>(i),id=deck+1;
            records.add(syzygy::object({{"id",id},{"rate",t->sampleRate},{"frames",t->frames},{"channels",t->channels},{"pcm",t->pcm.getFullPathName()}}));
            const auto add=[&](var command){events.add(syzygy::object({{"frame",0},{"cmd",command}}));};
            add(syzygy::object({{"t","alloc"},{"deck",deck},{"id",id},{"frames",t->frames},{"rate",t->sampleRate}}));
            const auto& c=channels[i];
            if constexpr(syzygy::EngineFileHost::sourceOnly)
                add(syzygy::object({{"t","strip"},{"deck",deck},{"trim",c.trim.getValue()},
                    {"low",c.low.getValue()},{"mid",c.mid.getValue()},{"high",c.hi.getValue()},
                    {"fader",c.fader.getValue()},{"curve",0}}));
            else
                add(syzygy::object({{"t","gain"},{"deck",deck},{"value",c.fader.getValue()}}));
            add(syzygy::object({{"t","mt"},{"deck",deck},{"on",mt[i].getToggleState()},{"studio",!syzygy::EngineFileHost::sourceOnly}}));
            add(syzygy::object({{"t","transport"},{"deck",deck},{"pos",decks[i].wave.position},
                {"rate",rate[i].getValue()},{"playing",true},{"at_ns",0}}));
        }
        if(records.isEmpty()){status.setText("Load a track first",dontSendNotification);return;}
        auto config=syzygy::object({{"rate",48000},{"channels",2},{"frames",48000*8},{"block",128},{"records",records},{"events",events}});
        if constexpr(syzygy::EngineFileHost::sourceOnly)
            config.getDynamicObject()->setProperty("mix","programme");
        const auto input=tempRoot.getNonexistentChildFile("programme", ".json");syzygy::writeJson(input,config);
        const auto destination=File::getSpecialLocation(File::userDocumentsDirectory).getChildFile("Syzygy Native Renders");
        if(requestedOutput==File{})destination.createDirectory();
        const auto output=requestedOutput==File{}?destination.getNonexistentChildFile("programme", ".f32"):requestedOutput;
        render.setEnabled(false);status.setText(syzygy::EngineFileHost::sourceOnly
            ?"Rendering with the source-built deck engine...":"Rendering through native engine...",dontSendNotification);
        preparationJobs.addJob(new Job([safe=Component::SafePointer<Booth>(this),input,output,retained=std::move(retained)] {
            String message;bool success=false;
            try {syzygy::EngineFileHost host(engineFile());host.render("offline",input,output);success=true;message="Rendered stereo Float32 48 kHz: "+output.getFullPathName();}
            catch(const std::exception& e){message=e.what();}
            MessageManager::callAsync([safe,message,success,output]{if(safe){safe->render.setEnabled(true);safe->status.setText(message,dontSendNotification);if(safe->afterRender)safe->afterRender(success,output);}});
        }),true);
    }
    void paint(Graphics& g) override {
        g.fillAll(syzygy::themeColour(*this,syzygy::ThemeRole::background));
        auto ribbon=getLocalBounds().reduced(6,4).removeFromTop(38).toFloat();
        g.setColour(syzygy::themeColour(*this,syzygy::ThemeRole::ribbon));g.fillRect(ribbon);
    }
    void paintOverChildren(Graphics& g)override{remoteCursors.paint(g);}
    bool keyPressed(const KeyPress& key)override{return midiPicker.isVisible()&&midiPicker.keyPressed(key);}
    void closeGridEditorsExcept(int deck){
        for(size_t i=0;i<decks.size();++i){
            auto& other=decks[i];
            if(static_cast<int>(i)==deck||!other.gridOpen)continue;
            other.wave.endGesture();
            other.gridOpen=false;
            other.grid.setVisible(false);
            midiGridAt[i]=0;
            other.resized();
        }
    }
    void refreshLibraryKey(){
        const auto available=[](const Deck& deck){return deck.track&&static_cast<bool>(deck.harmonicKey);};
        const auto find=[this,&available](bool playing,bool master){
            for(size_t i=0;i<decks.size();++i){
                const auto& deck=decks[i];
                if(available(deck)&&(!playing||deck.playing)&&(!master||deck.masterButton.getToggleState()))
                    return static_cast<int>(i);
            }
            return -1;
        };
        int reference=find(true,true);
        if(reference<0)reference=find(true,false);
        const int target=library.target.getSelectedItemIndex();
        if(reference<0&&target>=0&&available(decks[static_cast<size_t>(target)]))reference=target;
        if(reference<0)reference=find(false,false);
        library.setKeyReference(reference,reference<0?syzygy::HarmonicKey{}:decks[static_cast<size_t>(reference)].harmonicKey);
    }
    void focusDeck(int deck){
        focused=deck;
        if(singleDeck){
            closeGridEditorsExcept(focused);
            library.target.setSelectedId(focused+1,dontSendNotification);
        }
        refreshLibraryKey();
    }
    syzygy::BoothAppearance effectiveAppearance() const {
        return currentTheme({}).appearance;
    }
    void applyAppearance(){
        using R=syzygy::ThemeRole;
        skin.usePalette(effectiveAppearance());
        heading.setColour(Label::textColourId,syzygy::themeColour(*this,R::text));
        for(size_t i=0;i<decks.size();++i){
            auto tint=syzygy::mixerChannelColour(i,&channels[i]);
            channels[i].identify(static_cast<int>(i));
            decks[i].badge.setColour(Label::textColourId,tint);
            waveformLabels[i].setColour(Label::textColourId,tint);
            waveformLabels[i].setColour(Label::backgroundColourId,syzygy::themeColour(*this,R::panel));
            decks[i].metadata.setColour(Label::textColourId,syzygy::themeColour(*this,R::muted));
            decks[i].zoomLabel.setColour(Label::textColourId,syzygy::themeColour(*this,R::muted));
            const auto masterColor=syzygy::themeColour(*this,R::warning);
            decks[i].masterButton.setColour(TextButton::buttonOnColourId,masterColor);
            decks[i].masterButton.setColour(TextButton::textColourOnId,masterColor.contrasting());
            decks[i].refreshTrackDetails();
            decks[i].refreshHot();
            const bool preferRgb=appearance.preferImportedRgb[appearance.light?1:0];
            decks[i].wave.refreshAppearance(preferRgb);
            decks[i].overview.refreshAppearance(preferRgb);
        }
        fx.setAccent(skin.accent);
        sendLookAndFeelChange();
        for(auto* tool:std::initializer_list<DocumentWindow*>{appearanceWindow.get(),audioWindow.get(),
                midiWindow.get(),roomWindow.get(),recordingWindow.get(),performanceWindow.get(),programmeWindow.get()})
            if(tool)themeWindow(*tool,skin);
        if(auto* main=dynamic_cast<DocumentWindow*>(getTopLevelComponent()))themeWindow(*main,skin);
        if(recordingWindow)refreshRecordingStatus();
        if(appearanceWindow)appearanceWindow->panel->refresh(appearance.light);
        repaint();
    }
    void saveAppearance(){
        const auto data=appearance;
        saves.addJob(new Job([data,safe=SafePointer<Booth>(this)]{
            try{syzygy::saveBoothAppearance(syzygy::boothAppearanceFile(),data);}
            catch(const std::exception& e){
                const String error=e.what();
                MessageManager::callAsync([safe,error]{
                    if(safe&&!safe->closing->load())safe->status.setText(error,dontSendNotification);
                });
            }
        }),true);
    }
    void appearanceChanged(){
        applyAppearance();
        appearanceSaveTimer.startTimer(220);
    }
    syzygy::NamedTheme currentTheme(const String& name) const {
        auto snapshot=appearance;
        // Capture the legacy View accent in both modes when sharing a theme.
        if(viewPreferences.accent>0){
            constexpr std::array<juce::uint32,3> dark{0xff70bdff,0xffffbe75,0xffd8afff};
            constexpr std::array<juce::uint32,3> light{0xff175b93,0xff934a15,0xff673f98};
            const auto index=static_cast<size_t>(viewPreferences.accent-1);
            auto& a=snapshot.overrides[0][static_cast<size_t>(syzygy::ThemeRole::accent)];
            auto& b=snapshot.overrides[1][static_cast<size_t>(syzygy::ThemeRole::accent)];
            if(!a)a=dark[index];
            if(!b)b=light[index];
        }
        return {name,snapshot};
    }
    void applyNamedTheme(const syzygy::NamedTheme& theme){
        appearance=theme.appearance;
        if(viewPreferences.accent)applyViewCommand(30);
        appearanceChanged();
    }
    void chooseThemeFile(bool exporting){
        if(!appearanceWindow)return;
        auto& panel=*appearanceWindow->panel;
        auto name=panel.name.getText().trim();
        if(name.isEmpty())name="OpenBooth Theme";
        const auto snapshot=currentTheme(name);
        const auto start=File::getSpecialLocation(File::userDocumentsDirectory);
        const auto suggested=File::createLegalFileName(name)+".openbooththeme";
        themeChooser=std::make_unique<FileChooser>(exporting?"Export OpenBooth theme":"Import OpenBooth theme",
            exporting?start.getChildFile(suggested):start,"*.openbooththeme");
        themeChooser->launchAsync(FileBrowserComponent::canSelectFiles
            |(exporting?(FileBrowserComponent::saveMode|FileBrowserComponent::warnAboutOverwriting):FileBrowserComponent::openMode),
            [safe=SafePointer<Booth>(this),exporting,snapshot](const FileChooser& chooser){
                if(!safe||!safe->appearanceWindow)return;
                const auto path=chooser.getResult();
                if(path==File{})return;
                auto& panel=*safe->appearanceWindow->panel;
                try{
                    if(exporting){
                        // The chooser carries the extension filter and overwrite confirmation.
                        syzygy::writeTheme(path,snapshot);
                        panel.status.setText("Exported "+path.getFileName(),dontSendNotification);
                    }else{
                        const auto imported=syzygy::readTheme(path);
                        syzygy::saveNamedTheme(imported);
                        safe->applyNamedTheme(imported);
                        panel.reloadThemes();
                        panel.name.setText(imported.name,false);
                        panel.status.setText("Imported "+imported.name,dontSendNotification);
                    }
                }catch(const std::exception& e){
                    panel.status.setText(String(e.what()),dontSendNotification);
                }
            });
    }
    void showAppearance(){
        if(!appearanceWindow){
            appearanceWindow=std::make_unique<syzygy::AppearanceWindow>();
            appearanceWindow->setLookAndFeel(&skin);
            auto& panel=*appearanceWindow->panel;
            panel.switchMode=[this](bool light){
                if(appearance.light!=light){appearance.light=light;appearanceChanged();}
            };
            panel.selectTheme=[this](const syzygy::NamedTheme& theme){applyNamedTheme(theme);};
            panel.selectWaveform=[this](size_t index){
                syzygy::applyWaveformPreset(appearance,index);
                appearanceChanged();
            };
            panel.saveTheme=[this]{
                auto& editor=*appearanceWindow->panel;
                try{
                    const auto theme=currentTheme(syzygy::validatedThemeName(editor.name.getText()));
                    syzygy::saveNamedTheme(theme);
                    editor.reloadThemes();
                    editor.status.setText("Saved "+theme.name,dontSendNotification);
                }catch(const std::exception& e){
                    editor.status.setText(String(e.what()),dontSendNotification);
                }
            };
            panel.importTheme=[this]{chooseThemeFile(false);};
            panel.exportTheme=[this]{chooseThemeFile(true);};
            panel.currentColour=[this](syzygy::ThemeRole role){return effectiveAppearance().colour(role);};
            panel.editColour=[this](syzygy::ThemeRole role,Colour colour){
                appearance.active()[static_cast<size_t>(role)]=colour.getARGB();
                appearanceChanged();
            };
            panel.clearColour=[this](syzygy::ThemeRole role){
                appearance.active()[static_cast<size_t>(role)]=0;
                if(role==syzygy::ThemeRole::accent&&viewPreferences.accent){applyViewCommand(30);}
                appearanceChanged();
            };
            panel.clearTheme=[this]{
                appearance.active()={};
                appearance.preferImportedRgb[appearance.light?1:0]=false;
                if(viewPreferences.accent)applyViewCommand(30);
                appearanceChanged();
            };
        }
        themeWindow(*appearanceWindow,skin);
        appearanceWindow->panel->refresh(appearance.light);
        appearanceWindow->setVisible(true);
        appearanceWindow->toFront(true);
    }
    PopupMenu settingsMenu(){
        PopupMenu menu;
        menu.setLookAndFeel(&skin);
        const auto add=[&](int id,const String& label,juce_wchar icon){
            PopupMenu::Item item(label);
            item.itemID=id;
            item.setImage(skin.menuIcon(icon));
            menu.addItem(std::move(item));
        };
        add(1,appearance.light?"Switch to dark mode":"Switch to light mode",appearance.light?0xe51c:0xe518);
        add(2,"Appearance and colors",0xe40a);
        menu.addSeparator();
        add(3,"Audio",0xe050);
        add(4,"MIDI",0xe312);
        add(5,"Room",0xe7ef);
        add(6,"Recording and takes",Skin::recordSymbol);
        add(7,"Stream output",0xe639);
        add(8,"Performance",0xe9e4);
        return menu;
    }
    void openSetting(int id){
        switch(id){
            case 1: appearance.light=!appearance.light;appearanceChanged();break;
            case 2: showAppearance();break;
            case 3: showAudio();break;
            case 4: showMidi();break;
            case 5: showRoom();break;
            case 6: showRecording();break;
            case 7: showProgrammeOutput();break;
            case 8: showPerformance();break;
        }
    }
    void showSettingsMenu(){
        settingsMenu().showMenuAsync(PopupMenu::Options{}.withTargetComponent(settingsButton)
            .withMinimumWidth(218).withStandardItemHeight(30),[safe=SafePointer<Booth>(this)](int id){
                if(safe)safe->openSetting(id);
            });
    }
    void applyBoothView(bool updateDeckLayout=true){
        applyAppearance();
        for(size_t i=0;i<4;++i){
            decks[i].viewPreferences=viewPreferences;
            decks[i].autoCueOnLoad=(viewPreferences.autoCueDecks&(1<<i))!=0;
            decks[i].resized();
        }
        if(updateDeckLayout)setDeckView(viewPreferences.deckCount==0?automaticDeckCount:viewPreferences.deckCount);
        else resized();
        repaint();
    }
    void applyViewCommand(int command){
        using View=syzygy::BoothViewPreferences;
        switch(command){
            case 1: case 2: case 4: viewPreferences.deckCount=command;break;
            case 5: viewPreferences.deckCount=0;break;
            case 10: viewPreferences.sections=View::full;break;
            case 11: viewPreferences.sections=View::compact;break;
            case 12: viewPreferences.sections=View::controller;break;
            case 20: case 21: case 22: case 23: case 24: viewPreferences.sections^=1<<(command-20);break;
            case 30: case 31: case 32: case 33: viewPreferences.accent=command-30;break;
            case 40: viewPreferences={};break;
            case 50: case 51: case 52: viewPreferences.waveform=command-50;break;
            case 53: viewPreferences.zoomButtons=!viewPreferences.zoomButtons;break;
            case 60: case 61: case 62: case 63: viewPreferences.autoCueDecks^=1<<(command-60);break;
            default: return;
        }
        applyBoothView(command<=5||command==40);
        saves.addJob(new Job([file=syzygy::boothViewPreferencesFile(),options=viewPreferences,safe=SafePointer<Booth>(this)]{
            try{syzygy::saveBoothView(file,options);}
            catch(const std::exception& e){
                const String error=e.what();
                MessageManager::callAsync([safe,error]{
                    if(safe&&!safe->closing->load())safe->status.setText(error,dontSendNotification);
                });
            }
        }),true);
    }
    void showViewMenu(){
        using View=syzygy::BoothViewPreferences;
        PopupMenu menu,sections,accent,waveforms;
        menu.setLookAndFeel(&skin);
        menu.addItem(5,"Automatic deck layout",true,viewPreferences.deckCount==0);
        menu.addItem(1,"One deck",true,viewPreferences.deckCount==1);
        menu.addItem(2,"Two decks",true,viewPreferences.deckCount==2);
        menu.addItem(4,"Four decks",true,viewPreferences.deckCount==4);
        menu.addSeparator();
        menu.addItem(10,"Full layout",true,viewPreferences.sections==View::full);
        menu.addItem(11,"Compact layout",true,viewPreferences.sections==View::compact);
        menu.addItem(12,"Controller layout",true,viewPreferences.sections==View::controller);
        sections.addItem(20,"Additional track information",true,viewPreferences.shows(View::metadata));
        sections.addItem(21,"Transport and Grid row",true,viewPreferences.shows(View::transport));
        sections.addItem(22,"Pads and deck tools",true,viewPreferences.shows(View::pads));
        sections.addItem(23,"Tempo controls",true,viewPreferences.shows(View::tempo));
        sections.addItem(24,"Place overview above waveform",true,viewPreferences.shows(View::overviewOnTop));
        menu.addSubMenu("Deck controls",sections);
        const std::array<const char*,4> names{"Mint","Blue","Amber","Violet"};
        for(size_t i=0;i<names.size();++i)accent.addItem(30+static_cast<int>(i),names[i],true,viewPreferences.accent==static_cast<int>(i));
        menu.addSubMenu("Accent color",accent);
        waveforms.addItem(50,"Per deck",true,viewPreferences.waveform==perDeck);
        waveforms.addItem(51,"Stacked horizontal",true,viewPreferences.waveform==stackedHorizontal);
        waveforms.addItem(52,"Stacked vertical",true,viewPreferences.waveform==stackedVertical);
        waveforms.addSeparator();
        waveforms.addItem(53,"Show zoom buttons",true,viewPreferences.zoomButtons);
        menu.addSubMenu("Waveforms",waveforms);
        menu.addSeparator();
        menu.addItem(40,"Reset View settings");
        menu.showMenuAsync(PopupMenu::Options{}.withTargetComponent(layoutButton),[safe=SafePointer<Booth>(this)](int result){
            if(safe)safe->applyViewCommand(result);
        });
    }
    void setDeckView(int count){
        singleDeck=count==1;
        pairDecks=count==2;
        layoutButton.setButtonText(String(count)+(singleDeck?" DECK":" DECKS"));
        if(singleDeck)focusDeck(focused);
        resized();
    }
    void setSingleDeck(bool enabled){setDeckView(enabled?1:4);}
    void placeWaveforms(juce::Rectangle<int> bounds){
        const bool stacked=viewPreferences.waveform!=perDeck;
        const bool vertical=viewPreferences.waveform==stackedVertical;
        waveformStack.setBounds(bounds);
        waveformStack.setVisible(stacked);
        const int count=singleDeck?1:pairDecks?2:4;
        const int first=singleDeck?focused:pairDecks?(focused/2)*2:0;
        auto rows=waveformStack.getLocalBounds();
        for(size_t i=0;i<decks.size();++i){
            auto& deck=decks[i];
            auto& wave=deck.wave;
            const int lane=static_cast<int>(i)-first;
            const bool shown=lane>=0&&lane<count;
            Component& parent=stacked?waveformStack:static_cast<Component&>(deck);
            if(wave.getParentComponent()!=&parent){
                wave.endGesture();
                wave.setTransform({});
                parent.addChildComponent(wave);
                deck.resized();
            }
            wave.setVisible(!stacked||shown);
            wave.directWhileMoving=singleDeck;
            auto& label=waveformLabels[i];
            label.setVisible(stacked&&shown);
            if(!stacked||!shown)continue;
            auto strip=vertical?rows.removeFromLeft(rows.getWidth()/(count-lane)).reduced(1,0)
                               :rows.removeFromTop(rows.getHeight()/(count-lane)).reduced(0,1);
            label.setText(deck.badge.getText(),dontSendNotification);
            label.setColour(Label::textColourId,deck.badge.findColour(Label::textColourId));
            label.setBounds((vertical?strip.removeFromTop(18):strip.removeFromLeft(19)));
            if(vertical){
                wave.setBounds(0,0,strip.getHeight(),strip.getWidth());
                wave.setTransform(AffineTransform::rotation(MathConstants<float>::halfPi)
                    .translated(static_cast<float>(strip.getRight()),static_cast<float>(strip.getY())));
            }else{
                wave.setTransform({});
                wave.setBounds(strip);
            }
        }
    }
    void resized() override {
        if(midiPicker.isVisible()){midiPicker.hovered=-1;midiPicker.repaint();}
        midiPicker.setBounds(getLocalBounds());
        auto area=getLocalBounds().reduced(6,4);
        auto ribbon=area.removeFromTop(38).reduced(5,4);
        area.removeFromTop(4);
        const bool tiny=getWidth()<890;
        heading.setBounds(ribbon.removeFromLeft(tiny?0:106));
        const auto action=[&ribbon](Component& control,int width){control.setBounds(ribbon.removeFromRight(width).reduced(2,1));};
        action(settingsButton,82);
        action(recordButton,tiny?67:70);
        action(fxButton,34);
        action(layoutButton,tiny?59:66);
        deckFocus.setVisible(singleDeck);
        deckPair.setVisible(pairDecks);
        if(singleDeck){
            action(deckFocus,86);
            deckFocus.setSelectedId(focused+1,dontSendNotification);
        }else deckFocus.setBounds({});
        if(pairDecks){
            action(deckPair,98);
            deckPair.setSelectedId(focused/2+1,dontSendNotification);
        }else deckPair.setBounds({});

        const auto rotaryCell=[&ribbon,tiny](Label& label,Slider& knob,int width){
            auto cell=ribbon.removeFromLeft(tiny?39:28+width);
            if(tiny){
                label.setBounds(cell.removeFromTop(10));
                knob.setBounds(cell.withSizeKeepingCentre(22,22));
            }else{
                knob.setBounds(cell.removeFromRight(28));
                label.setBounds(cell);
            }
            label.setFont(FontOptions(tiny?8.5f:11.f));
            label.setJustificationType(tiny?Justification::centred:Justification::centredRight);
            label.setBorderSize({0,0,0,tiny?0:3});
        };
        rotaryCell(masterLabel,master,43);
        masterMeter.setBounds(ribbon.removeFromLeft(tiny?38:65).reduced(4,9));
        ribbon.removeFromLeft(4);
        rotaryCell(phonesLabel,phonesLevel,56);
        rotaryCell(mixLabel,phonesMix,51);
        const bool collapseLibrary=libraryNeedsDeckFocus();
        if(fxOpen){
            fx.setBounds(area.removeFromTop(syzygy::BeatFx::preferredHeight(area.getWidth(),libraryOpen&&!collapseLibrary)));
            area.removeFromTop(4);
        }
        auto footer=area.removeFromBottom(26);
        const auto librarySlot=footer.withSizeKeepingCentre(jmin(108,footer.getWidth()),footer.getHeight());
        auto leftFooter=footer.removeFromLeft(librarySlot.getX()-footer.getX());
        footer.removeFromLeft(librarySlot.getWidth());
        libraryButton.setBounds(librarySlot.reduced(3,2));
        midiPicker.instructionBounds=leftFooter;
        audioSummary.setBounds(leftFooter.removeFromLeft(jmin(148,leftFooter.getWidth()/3)).reduced(3,0));
        roomState.setBounds(leftFooter.removeFromRight(jmin(115,leftFooter.getWidth()/3)).reduced(3,0));
        status.setBounds(leftFooter.reduced(4,0));
        if constexpr(syzygy::EngineFileHost::sourceOnly)
            crossfader.setBounds(footer.removeFromRight(jmin(480,footer.getWidth())));
        libraryButton.setToggleState(libraryOpen&&!libraryNeedsDeckFocus(),dontSendNotification);
        const bool gridEditing=std::any_of(decks.begin(),decks.end(),[](const Deck& d){return d.gridOpen;});
        const bool compactBooth=!singleDeck&&!pairDecks&&getHeight()<740;
        library.setVisible(libraryOpen&&!collapseLibrary);updateLibraryWatch();
        if(libraryOpen&&!collapseLibrary){
            const bool compactLibrary=compactBooth||(!singleDeck&&!pairDecks&&(gridEditing||fxOpen)&&getHeight()<850);
            const bool narrowFocus=singleDeck&&syzygy::UsbBrowser::narrowToolbar(area.getWidth());
            const int libraryHeight=compactBooth&&fxOpen?100:compactLibrary?120:narrowFocus?200:210;
            const int heightLimit=area.getHeight()/(narrowFocus?2:3);
            library.setBounds(area.removeFromBottom(jmin(libraryHeight,heightLimit)));
        }
        const bool verticalWaveforms=viewPreferences.waveform==stackedVertical;
        const int stackWidth=verticalWaveforms?jlimit(72,224,area.getWidth()/7):0;
        juce::Rectangle<int> waveBounds;
        if(viewPreferences.waveform==stackedHorizontal){
            waveBounds=area.removeFromTop(jlimit(52,210,area.getHeight()/4));
            area.removeFromTop(4);
        }else if(verticalWaveforms){
            waveBounds={area.getCentreX()-stackWidth/2,area.getY(),stackWidth,area.getHeight()};
            if(singleDeck)waveBounds.setX(area.getRight()-170-stackWidth);
        }
        placeWaveforms(waveBounds);
        const bool showTempo=viewPreferences.shows(syzygy::BoothViewPreferences::tempo);
        const auto place=[this,showTempo](size_t i,juce::Rectangle<int> bounds){
            auto& deck=decks[i];
            for(auto* control:std::initializer_list<Component*>{&mt[i],&tempoRange[i],&tempoReset[i],&rate[i],&deck.minus,&deck.plus})
                control->setVisible(showTempo);
            auto footer=bounds.removeFromBottom(showTempo?27:0);
            const bool narrow=footer.getWidth()<360;
            mt[i].setButtonText(narrow?"KEY LOCK":"MASTER TEMPO");
            mt[i].setTooltip("Master Tempo (key lock)");
            mt[i].setBounds(footer.removeFromLeft(narrow?76:120).reduced(2));
            deck.minus.setBounds(footer.removeFromLeft(24).reduced(1,3));
            deck.plus.setBounds(footer.removeFromLeft(24).reduced(1,3));
            tempoRange[i].setBounds(footer.removeFromRight(narrow?45:54).reduced(2));
            tempoReset[i].setBounds(footer.removeFromRight(narrow?49:59).reduced(2));
            rate[i].setBounds(footer.reduced(3));
            deck.setBounds(bounds);
        };
        if(singleDeck){for(size_t i=0;i<4;++i){const bool visible=static_cast<int>(i)==focused;decks[i].setVisible(visible);channels[i].setVisible(visible);rate[i].setVisible(visible);tempoRange[i].setVisible(visible);tempoReset[i].setVisible(visible);mt[i].setVisible(visible);decks[i].minus.setVisible(visible);decks[i].plus.setVisible(visible);}
            auto strip=area.removeFromRight(170);area.removeFromRight(stackWidth);channels[static_cast<size_t>(focused)].setBounds(strip);place(static_cast<size_t>(focused),area);return;}
        const int mixerWidth=jlimit(244,316,area.getWidth()/5);
        const int middle=mixerWidth+stackWidth,gap=8,w=(area.getWidth()-middle-gap*2)/2;
        if(pairDecks){
            const auto first=static_cast<size_t>(focused/2*2);
            for(size_t i=0;i<4;++i){
                const bool visible=i==first||i==first+1;
                for(auto* c:std::initializer_list<Component*>{&decks[i],&channels[i],&rate[i],&tempoRange[i],&tempoReset[i],&mt[i],&decks[i].minus,&decks[i].plus})
                    c->setVisible(visible);
                if(!visible)continue;
                const auto col=static_cast<int>(i-first);
                place(i,{area.getX()+col*(w+middle+gap*2),area.getY(),w,area.getHeight()});
                channels[i].setBounds(area.getX()+w+gap+col*(mixerWidth/2+stackWidth),area.getY(),mixerWidth/2,area.getHeight());
            }
            return;
        }
        const int deckSpace=area.getHeight()-gap;
        const bool topGrid=decks[0].gridOpen||decks[1].gridOpen;
        const bool bottomGrid=decks[2].gridOpen||decks[3].gridOpen;
        const int gridRoom=deckSpace<460?27:0;
        const int topHeight=deckSpace/2+gridRoom*(static_cast<int>(topGrid)-static_cast<int>(bottomGrid));
        for(size_t i=0;i<4;++i){const int row=static_cast<int>(i)/2,col=static_cast<int>(i)%2;
            const int y=area.getY()+(row==0?0:topHeight+gap);
            const int height=row==0?topHeight:deckSpace-topHeight;
            decks[i].setVisible(true);channels[i].setVisible(true);rate[i].setVisible(true);tempoRange[i].setVisible(true);tempoReset[i].setVisible(true);mt[i].setVisible(true);
            place(i,{area.getX()+col*(w+middle+gap*2),y,w,height});
            channels[i].setBounds(area.getX()+w+gap+col*(mixerWidth/2+stackWidth),y,mixerWidth/2,height);
        }
    }
};
#include "BoothSharedTracks.h"
#include "BoothSharedJog.h"
#include "BoothSync.h"
#include "BoothSessionExit.h"
#include "BoothRoomPanel.h"
#include "BoothPerformance.h"
#include "BoothSharedGrid.h"
#include "BoothServo.h"
#include "Inpulse500Tests.h"
class Window : public DocumentWindow {
public:
    Window(bool visible=true,bool normalLaunch=false):DocumentWindow("OpenBooth Development "+String(SYZYGY_VERSION),Colour(0xff151719),DocumentWindow::allButtons){
        setUsingNativeTitleBar(true);setContentOwned(new Booth(),true);setResizable(true,false);
        themeWindow(*this,static_cast<Booth*>(getContentComponent())->skin);
        const auto& desktop=Desktop::getInstance();
        const auto* display=desktop.getDisplays().getDisplayForPoint(desktop.getMainMouseSource().getScreenPosition().roundToInt());
        if(visible&&display){
            const auto bounds=fittedWindowBounds(display->userArea,windowFrame(*this),{1440,900});
            if(!bounds.isEmpty()){
                setBounds(bounds);
                if(normalLaunch){
                    auto& booth=*static_cast<Booth*>(getContentComponent());
                    if(bounds.getWidth()<1024||bounds.getHeight()<620)booth.automaticDeckCount=1;
                    else if(bounds.getHeight()<800)booth.automaticDeckCount=2;
                }else if(bounds.getWidth()<1024||bounds.getHeight()<620)
                    static_cast<Booth*>(getContentComponent())->setSingleDeck(true);
            }
        }else centreWithSize(1440,900);
        if(normalLaunch){
            auto& booth=*static_cast<Booth*>(getContentComponent());
            booth.viewPreferences=syzygy::readBoothView(syzygy::boothViewPreferencesFile());
            booth.appearance=syzygy::readBoothAppearance(syzygy::boothAppearanceFile());
            booth.applyBoothView();
        }
        setVisible(visible);
    }
    void closeButtonPressed() override {JUCEApplication::getInstance()->systemRequestedQuit();}
};
struct EventLoopProbe : Timer {
    std::vector<double> gaps;
    double last=Time::getMillisecondCounterHiRes();
    EventLoopProbe(){startTimer(10);}
    void timerCallback() override {const auto now=Time::getMillisecondCounterHiRes();gaps.push_back(now-last);last=now;}
    var report(){auto copy=gaps;std::sort(copy.begin(),copy.end());
        return syzygy::object({{"samples",static_cast<int>(copy.size())},
            {"p95Ms",copy.empty()?0:copy[static_cast<size_t>((copy.size()-1)*.95)]},
            {"maxMs",copy.empty()?0:copy.back()}});
    }
};
#include "FrameProfile.h"
#include "WaveWindowProfile.h"
#include "LibraryWindowProfile.h"
#include "LibrarySourceProfile.h"
#include "WaveRasterTests.h"
void prepareMidiLoopDeck(Deck& deck){
    auto track=std::make_shared<Track>();
    track->title="MIDI loop fixture";
    track->duration=60;
    track->bpm=120;
    track->grid={120,0,{},false};
    deck.show(track);
    deck.loopBeats=4;
    deck.applyQuantization(syzygy::QuantizationSetting{4,true}.encode());
    deck.setPosition(3.26);
    deck.refreshLoopButtons();
}

class App : public JUCEApplication {
public:
    const String getApplicationName() override{return "OpenBooth";}
    const String getApplicationVersion() override{return SYZYGY_VERSION;}
    void initialise(const String& commandLine) override {
        textLookAndFeel=std::make_unique<AppTextLookAndFeel>();
        LookAndFeel::setDefaultLookAndFeel(textLookAndFeel.get());
        StringArray args;args.addTokens(commandLine,true);args.trim();for(auto& a:args)a=a.unquoted();
        // Explicit acceptance modes never fall through to the user's profile.
        const StringArray acceptanceModes{"--acceptance-profile-probe","--decode-file-test","--capture","--capture-four","--capture-render","--deck-gestures-test","--engine-goldens","--engine-health-tests","--enumerate-outputs","--fx-controls-test","--frame-profile","--gesture-tests","--musical-loop-boundaries-test","--hot-cue-countdown-test","--auto-cues-test","--idle-probe","--library-drag-test","--inpulse-500-test","--midi-inputs-test","--club-midi-test","--midi-controls-test","--midi-picker-test","--midi-profile-reload-test","--midi-router-test","--mixer-controls-test","--mixer-layout-test","--file-picker-test","--m4a-reject-retry-test","--room-m4a-guard-test","--probe-writer-test","--probe-writer-failure-test","--muted-live-test","--native-controls-test","--native-four-deck-audio-test","--native-fx-audio-test","--native-gestures-audio-test","--native-jog-probe","--native-mixer-audio-test","--native-recording-test","--recorder-tests","--recording-boundary-test","--recording-lifecycle-test","--recording-source-failure-test","--recording-recover-test","--recording-opening-failure-test","--recording-stop-boundary-test","--upload-lifecycle-test","--upload-pressure-test","--room-transport-probe","--shared-deck-state-probe","--shared-mixer-probe","--unsupported-cue-test","--usb-capture","--usb-render","--source-playback-test","--source-pcm-retirement-test","--source-preparation-test","--wave-columns","--wave-raster-tests","--wave-window-profile","--library-window-profile","--library-source-profile","--room-code-copy-test"};
        if(!args.isEmpty()&&(acceptanceModes.contains(args[0])||args[0]=="--solo-cue-test"||args[0]=="--audio-preferences-test"||args[0]=="--recording-folder-test")&&SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME","").isEmpty()){
            temporaryTestProfile=File::getSpecialLocation(File::tempDirectory).getChildFile("SyzygyNative-acceptance-"+Uuid().toString());
            if(temporaryTestProfile.createDirectory().failed()){setApplicationReturnValue(1);quit();return;}
#if JUCE_WINDOWS
            const auto environmentError=_wputenv_s(L"SYZYGY_NATIVE_PREVIEW_HOME",temporaryTestProfile.getFullPathName().toWideCharPointer());
#else
            const auto environmentError=setenv("SYZYGY_NATIVE_PREVIEW_HOME",temporaryTestProfile.getFullPathName().toRawUTF8(),1);
#endif
            if(environmentError!=0){setApplicationReturnValue(1);quit();return;}
        }

        if(args.size()==3&&args[0]=="--acceptance-profile-probe"){syzygy::writeJson(File(args[2]),syzygy::object({{"status","PASS"},{"targetIsAcceptance",acceptanceModes.contains(args[1])},{"automaticTestProfile",temporaryTestProfile.getFullPathName()},{"configuredProfile",SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME","")},{"audioDeviceOpened",false},{"midiDeviceOpened",false}}));quit();return;}
        if((args.size()==3||args.size()==4)&&args[0]=="--decode-file-test"){
            const File source(args[1]),out(args[2]);const auto pcm=out.withFileExtension("f32");
            const auto work=out.getParentDirectory().getChildFile("decode-test-"+Uuid().toString());bool created=false;
            try{
                if(out.exists()||pcm.exists())throw std::runtime_error("Decode test output already exists");
                if(work.createDirectory().failed())throw std::runtime_error("Cannot create private decode test directory");created=true;
                DecodeObservation observed;
                auto input=source;
                if(args.size()==4){
                    const File replacement(args[3]);
                    input=work.getChildFile("input"+source.getFileExtension());
                    const auto staged=work.getChildFile("replacement"+source.getFileExtension());
                    if(source.getSize()!=replacement.getSize()||!source.copyFileTo(input)||!replacement.copyFileTo(staged)
                       ||!staged.setLastModificationTime(input.getLastModificationTime()))
                        throw std::runtime_error("Cannot prepare equal-size replacement fixture");
                    observed.afterHash=[input,staged]{
                        // Switch only the disposable copy, preserving size and modification time.
                        if(!staged.replaceFileIn(input))throw std::runtime_error("Cannot swap decode fixture");
                    };
                }
                auto track=decodeTrack(input,work,std::make_shared<std::atomic_bool>(false),{},{},&observed);
                if(!track->pcm.moveFileTo(pcm))throw std::runtime_error("Cannot preserve decoded test output");
                syzygy::writeJson(out,syzygy::object({{"status","PASS"},{"sourceIdentity",track->identity},{"frames",track->frames},
                    {"rate",track->sampleRate},{"channels",track->channels},{"readerCalls",observed.reads},{"decodeMs",observed.milliseconds},
                    {"blockFrames",65536},{"pcmSHA256",syzygy::fileHash(pcm)},{"audioDeviceOpened",false},{"midiDeviceOpened",false}}));
            }catch(const std::exception& e){if(!out.exists())syzygy::writeJson(out,syzygy::object({{"status","FAIL"},{"message",String(e.what())},{"audioDeviceOpened",false},{"midiDeviceOpened",false}}));setApplicationReturnValue(1);}
            if(created)work.deleteRecursively();quit();return;
        }
        if(args.size()==3&&args[0]=="--shared-deck-state-probe"){
            try{deckStateProbe=std::make_unique<syzygy::DeckStateProbe>(File(args[1]),File(args[2]),nodeFile(),resources().getChildFile("Network/room-client.mjs"),[this]{quit();});}
            catch(const std::exception& e){syzygy::writeJson(File(args[2]),syzygy::object({{"status","FAIL"},{"message",String(e.what())}}));setApplicationReturnValue(1);quit();}return;
        }
        if(args.size()==3&&args[0]=="--room-transport-probe"){
            const File out(args[2]);
            try{
                const auto config=syzygy::readJson(File(args[1]));
                if(!config.isObject())throw std::runtime_error("Invalid room probe configuration");
                if(out.getParentDirectory().createDirectory().failed())
                    throw std::runtime_error("Cannot create room probe output directory");
                const auto controls=out.withFileExtension("commands.json");
                auto events=std::make_shared<Array<var>>();
                auto failed=std::make_shared<bool>(false);
                auto stateWriter=std::make_shared<syzygy::ProbeStateWriter>(out);
                const auto post=[stateWriter,events,failed](const String& status){
                    stateWriter->post(syzygy::object({{"status",status},{"audioDeviceOpened",false},
                        {"midiDeviceOpened",false},{"chromium",false},{"events",*events},{"errorObserved",*failed}}));
                };
                roomProbe=std::make_unique<syzygy::RoomBridge>();
                roomProbe->start(nodeFile(),resources().getChildFile("Network/room-client.mjs"));
                auto initial=config.clone();
                initial.getDynamicObject()->setProperty("t","start");
                if(!roomProbe->send(initial))throw std::runtime_error("Cannot queue room request");
                roomProbe->onMessage=[events,failed,post](const var& message){
                    if(message["t"].toString()=="error")*failed=true;
                    if(events->size()<2048)events->add(message);
                    post("RUNNING");
                };
                const auto started=Time::getMillisecondCounterHiRes();
                const auto duration=jlimit(1000,60000,config["durationMs"].isVoid()?15000:static_cast<int>(config["durationMs"]));
                testTimer=std::make_unique<CallbackTimer>();
                testTimer->action=[this,post,stateWriter,controls,started,duration,last=0]() mutable {
                    if(controls.existsAsFile()&&controls.getSize()<8*1024*1024)try{
                        const auto commands=syzygy::readJson(controls);
                        if(auto* rows=commands.getArray())for(const auto& row:*rows){
                            const int id=row["id"];
                            if(id<=last)continue;
                            last=id;
                            if(!roomProbe->send(row["command"]))
                                roomProbe->onMessage(syzygy::object({{"t","error"},{"message","Room command queue rejected input"}}));
                        }
                    }catch(...){}
                    if(Time::getMillisecondCounterHiRes()-started<duration)return;
                    testTimer->stopTimer();
                    roomProbe->stop();
                    post("CAPTURED");
                    if(!stateWriter->stop())setApplicationReturnValue(1);
                    quit();
                };
                post("RUNNING");
                testTimer->startTimer(25);
            }catch(const std::exception& e){
                setApplicationReturnValue(1);
                const auto failure=syzygy::object({{"status","FAIL"},{"message",String(e.what())}});
                // The output itself may be the reason the probe could not start.
                (void)out.replaceWithText(JSON::toString(failure));
                quit();
            }
            return;
        }
        if(args.size()==2&&args[0]=="--gesture-tests"){const File out(args[1]);out.getParentDirectory().createDirectory();const auto result=syzygy::gestureTests();syzygy::writeJson(out,result);if(result["status"].toString()!="PASS")setApplicationReturnValue(1);quit();return;}
        if(args.size()==2&&args[0]=="--probe-writer-test"){
            const File out(args[1]);
            out.getParentDirectory().createDirectory();
            const auto result=syzygy::probeStateWriterTests(out);
            syzygy::writeJson(out,result);
            if(result["status"].toString()!="PASS")setApplicationReturnValue(1);
            quit();return;
        }
        if(args.size()==3&&args[0]=="--probe-writer-failure-test"){
            syzygy::probeStateWriterFailureTest(File(args[1]),File(args[2]));
            setApplicationReturnValue(1);
            quit();return;
        }
        if(args.size()==2&&args[0]=="--room-code-copy-test"){
            const File out(args[1]);
            out.getParentDirectory().createDirectory();
            const auto result=syzygy::RoomCodeCopyTest::run();
            syzygy::writeJson(out,result);
            if(result["status"].toString()!="PASS")setApplicationReturnValue(1);
            quit();
            return;
        }
        if(args.size()==2&&args[0]=="--recorder-tests"){const File out(args[1]);out.getParentDirectory().createDirectory();const auto result=syzygy::recorderTests(out.withFileExtension("files"));syzygy::writeJson(out,result);if(result["status"].toString()!="PASS")setApplicationReturnValue(1);quit();return;}
        if(args.size()==2&&args[0]=="--midi-router-test") {const File out(args[1]);out.getParentDirectory().createDirectory();const auto result=syzygy::midiRouterTests();syzygy::writeJson(out,result);if(result["status"].toString()!="PASS")setApplicationReturnValue(1);quit();return;}
        if(args.size()==4 && args[0]=="--engine-goldens") {
            try {
                syzygy::EngineFileHost host{File(args[1])};File source(args[2]),out(args[3]);out.createDirectory();Array<var> rows;
                const auto reference=syzygy::readJson(source.getChildFile("result.json"));
                for(const auto& row:*reference["rows"].getArray()){
                    const auto name=row["case"].toString();auto result=host.render(row["mode"].toString().substring(2),source.getChildFile(name+".json"),out.getChildFile(name+".f32"));
                    if(result["sha256"].toString()!=row["sha256"].toString())throw std::runtime_error(("Golden mismatch: "+name).toStdString());
                    result.getDynamicObject()->setProperty("case",name);rows.add(result);
                }
                syzygy::writeJson(out.getChildFile("result.json"),syzygy::object({{"status","PASS"},{"audioDeviceOpened",false},{"rows",rows}}));
            }catch(const std::exception& e){Logger::writeToLog(e.what());setApplicationReturnValue(1);}
            quit();return;
        }
        if(args.size()==3 && args[0]=="--wave-columns") {
            try {
                const auto fixture=syzygy::readJson(File(args[1]));MemoryBlock bytes;MemoryOutputStream decoded(bytes,false);
                if(!Base64::convertFromBase64(decoded,fixture["threeBand"].toString()))throw std::runtime_error("Invalid base64 fixture");decoded.flush();
                const auto* begin=static_cast<const unsigned char*>(bytes.getData());std::vector<unsigned char> data(begin,begin+bytes.getSize());Array<var> rows;
                for(const auto& row:*fixture["windows"].getArray()) {auto h=syzygy::waveColumn(data,row["start"],row["end"],static_cast<float>(static_cast<double>(row["amplitude"])));Array<var> values;for(float v:h)values.add(v);rows.add(values);}
                syzygy::writeJson(File(args[2]),rows);
            }catch(const std::exception& e){Logger::writeToLog(e.what());setApplicationReturnValue(1);}quit();return;
        }
        if(args.size()==2&&args[0]=="--enumerate-outputs"){
            Array<var> names;for(const auto& name:syzygy::outputDevices())names.add(name);
            syzygy::writeJson(File(args[1]),syzygy::object({{"status",names.isEmpty()?"FAIL":"PASS"},{"audioDeviceOpened",false},{"outputs",names}}));if(names.isEmpty())setApplicationReturnValue(1);quit();return;
        }
        window=std::make_unique<Window>(!(args.size()==3&&args[0]=="--shared-mixer-probe"),args.isEmpty());
        if(args.isEmpty()&&syzygy::MidiPanel::startupInputFile().existsAsFile()){
            auto* booth=static_cast<Booth*>(window->getContentComponent());
            booth->ensureMidiPanel();
            booth->midiPanel->startRememberedInputs();
        }
        if(args.size()==3&&args[0]=="--audio-preferences-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());
            const File out(args[1]);
            const String action=args[2],wanted="Fixture USB Interface",other="Fixture Laptop Speakers";
            bool pass=false,missingBlocked=false,reconnected=false,defaultAllowed=false;
           #if defined(SYZYGY_SOURCE_ONLY)
            if(action=="diagnostics"){
                const auto timing=performanceOutputTiming(syzygy::sourceDeviceConfiguration("Fixture backend",48000,480,240),48000);
                const auto unknown=performanceOutputTiming(syzygy::sourceDeviceConfiguration("Fixture backend",48000,0,-1),48000);
                const auto software=booth->performanceReport()["audio"];
                const bool configured=timing["backend"].toString()=="Fixture backend"
                    &&static_cast<int>(timing["bufferFrames"])==480
                    &&static_cast<double>(timing["bufferDurationMs"])==10
                    &&static_cast<double>(timing["deviceReportedLatencyMs"])==5;
                const bool unavailable=unknown["bufferFrames"].isVoid()&&unknown["bufferDurationMs"].isVoid()
                    &&unknown["deviceReportedLatencyMs"].isVoid()&&software["backend"].isVoid()
                    &&software["bufferDurationMs"].isVoid()&&software["deviceReportedLatencyMs"].isVoid();
                const bool scope=timing["periodFrames"].isVoid()&&timing["queueDurationMs"].isVoid()
                    &&timing["endToEndLatencyMs"].isVoid()&&software["endToEndLatencyMs"].isVoid();
                auto playback=std::make_unique<syzygy::experimental::SourcePlayback>(48000,1024*1024);
                const auto messageAfter=[&](auto exercise){
                    auto callback=std::make_unique<syzygy::SourceDeviceCallback>(*playback,2,48000,booth->engine.recorder,booth->engine.programmeOutput);
                    exercise(*callback);
                    if(const auto* fault=callback->faultMessage())return String(fault);
                    return String{};
                };
                const auto normal=messageAfter([](auto& callback){callback.checkDeviceFormat(48000,2,480);});
                const auto format=messageAfter([](auto& callback){callback.checkDeviceFormat(44100,2,480);});
                const auto buffer=messageAfter([](auto& callback){callback.checkDeviceFormat(48000,2,0);});
                const auto stopped=messageAfter([](auto& callback){callback.audioDeviceStopped();});
                const auto driver=messageAfter([](auto& callback){
                    callback.audioDeviceError("Fixture driver error");
                    callback.audioDeviceStopped();
                });
                std::array<float,4> invalidOutput{1,1,1,1};
                const auto render=messageAfter([&](auto& callback){
                    float* outputs[]{invalidOutput.data()};
                    callback.renderAt(outputs,1,static_cast<int>(invalidOutput.size()),0);
                });
                const bool faults=normal.isEmpty()&&format.contains("sample rate")&&buffer.contains("buffer size")
                    &&stopped=="Audio output stopped."&&driver=="The audio driver reported an error."
                    &&render.contains("invalid output block")&&invalidOutput==std::array<float,4>{};
                const bool ok=configured&&unavailable&&scope&&faults;
                syzygy::writeJson(out,syzygy::object({{"status",ok?"PASS":"FAIL"},{"configured",configured},
                    {"unavailable",unavailable},{"scope",scope},{"fixtureTiming",timing},{"audioDeviceOpened",false},
                    {"faultRouting",faults},{"faultMessages",syzygy::object({{"format",format},{"buffer",buffer},
                        {"stopped",stopped},{"driverBeforeStop",driver},{"render",render}})}}));
                if(!ok)setApplicationReturnValue(1);
                quit();return;
            }
           #endif
            if(action=="startup"){
                struct StartupChecks { int attempts=0, step=0; bool opened=false, retained=false, cancelled=false; };
                const auto checks=std::make_shared<StartupChecks>();
                booth->audioPreferences.device=wanted;
                booth->outputScannerForTest=[wanted]{return StringArray{wanted};};
                const bool autoRoute=booth->routing.getSelectedId()==3;
                booth->audioStarter=[booth,out,checks]{
                    ++checks->attempts;
                    booth->startSimulation(out.withFileExtension("ipc.json"),
                        syzygy::LiveEngine::preferredSourceChannels(4,4,booth->routing.getSelectedId()==3));
                    return true;
                };
                const auto deadline=Time::getMillisecondCounterHiRes()+10000;
                booth->scanOutputs(true);
                testTimer=std::make_unique<CallbackTimer>();
                testTimer->action=[this,booth,out,wanted,other,checks,deadline,autoRoute]{
                    if(checks->step==0&&booth->audioReady){
                        checks->opened=autoRoute&&checks->attempts==1&&booth->outputDevice.getText()==wanted
                            &&booth->engine.snapshot().channels==4&&booth->channels[0].cue.isEnabled()
                            &&std::none_of(booth->decks.begin(),booth->decks.end(),[](const Deck& deck){return deck.track||deck.playing;});
                        booth->stopAudio();
                        booth->outputScannerForTest=[other]{return StringArray{other};};
                        booth->scanOutputs(true);
                        checks->step=1;
                    }else if(checks->step==1&&!booth->scanningOutputs){
                        checks->retained=checks->attempts==1&&!booth->engine.running()
                            &&booth->audioPreferences.device==wanted&&booth->outputChoiceProblem().contains("Saved output unavailable");
                        booth->outputScannerForTest=[wanted]{return StringArray{wanted};};
                        booth->scanOutputs(true);
                        booth->audioButton.onClick();
                        checks->step=2;
                    }else if(checks->step==2&&!booth->scanningOutputs){
                        checks->cancelled=checks->attempts==1&&!booth->engine.running();
                        checks->step=3;
                    }
                    if(checks->step!=3&&Time::getMillisecondCounterHiRes()<deadline)return;
                    const bool stereoFallback=syzygy::LiveEngine::preferredSourceChannels(2,4,true)==2
                        &&syzygy::LiveEngine::preferredSourceChannels(8,2,false)==2;
                    const bool ok=checks->opened&&checks->retained&&checks->cancelled&&stereoFallback;
                    syzygy::writeJson(out,syzygy::object({{"status",ok?"PASS":"FAIL"},{"audioDeviceOpened",false},
                        {"openedWithoutTrackOrPlay",checks->opened},{"missingSavedDeviceRetained",checks->retained},
                        {"cancelledBeforeOpen",checks->cancelled},{"autoFourChannel",checks->opened},{"stereoFallback",stereoFallback},{"openAttempts",checks->attempts}}));
                    testTimer->stopTimer();
                    if(!ok)setApplicationReturnValue(1);
                    quit();
                };
                testTimer->startTimer(15);
                return;
            }
            if(action=="refresh"){
                struct LibraryWorkerGate{
                    std::atomic<bool> waiting{false};
                    WaitableEvent release;
                };
                auto libraryGate=std::make_shared<LibraryWorkerGate>();
                booth->jobs.addJob(new Job([libraryGate]{
                    libraryGate->waiting=true;
                    libraryGate->release.wait(5000);
                    libraryGate->waiting=false;
                }),true);
                booth->audioPreferences.device=wanted;
                booth->outputNames={wanted};
                booth->updateOutputChoices();
                booth->outputScannerForTest=[wanted,other]{return StringArray{other,wanted};};
                booth->showAudio();
                struct RefreshChecks{bool newOutput=false,visibleDidNotRefresh=false;};
                auto checks=std::make_shared<RefreshChecks>();
                const auto deadline=Time::getMillisecondCounterHiRes()+2000;
                testTimer=std::make_unique<CallbackTimer>();
                testTimer->action=[this,booth,out,wanted,other,checks,deadline,libraryGate]{
                    const bool selected=booth->outputDevice.getText()==wanted&&booth->audioPreferences.device==wanted;
                    if(!checks->newOutput&&!booth->scanningOutputs&&booth->outputNames.contains(other)){
                        checks->newOutput=selected;
                        booth->showAudio();
                        checks->visibleDidNotRefresh=!booth->scanningOutputs;
                        booth->outputScannerForTest=[wanted]{return StringArray{wanted};};
                        booth->audioWindow->closeButtonPressed();
                        booth->showAudio();
                    }
                    const bool refreshedOnReopen=checks->newOutput&&!booth->scanningOutputs
                        &&!booth->outputNames.contains(other)&&selected;
                    if(!refreshedOnReopen&&Time::getMillisecondCounterHiRes()<deadline)return;
                    testTimer->stopTimer();
                    const bool libraryWorkerHeld=libraryGate->waiting.load();
                    libraryGate->release.signal();
                    const bool ok=refreshedOnReopen&&checks->visibleDidNotRefresh&&libraryWorkerHeld;
                    syzygy::writeJson(out,syzygy::object({{"status",ok?"PASS":"FAIL"},{"newOutputVisible",checks->newOutput},
                        {"visiblePanelDidNotRescan",checks->visibleDidNotRefresh},{"removedOutputGoneOnReopen",refreshedOnReopen},
                        {"savedOutputRetained",selected},{"libraryWorkerHeld",libraryWorkerHeld},{"audioDeviceOpened",false}}));
                    if(!ok)setApplicationReturnValue(1);
                    quit();
                };
                testTimer->startTimer(15);return;
            }else if(action=="failure"){
                booth->outputScannerForTest=[wanted]{return StringArray{wanted};};
                booth->outputNames={wanted};booth->updateOutputChoices();
                booth->audioStarter=[]()->bool{throw std::runtime_error("Fixture output rejected opening");};
                const bool rejected=!booth->openAudio();
                booth->showAudio();booth->audioWindow->closeButtonPressed();booth->showAudio();
                const auto panelText=[booth]{return booth->audioWindow->panel->report()["status"].toString();};
                const bool openingError=rejected&&panelText().contains("Fixture output rejected opening");
                booth->routing.setSelectedId(2,dontSendNotification);booth->routing.onChange();
                const bool clearedWhenChanged=!panelText().contains("Fixture output rejected opening");
                booth->audioStarter=[booth,out]{booth->startSimulation(out.withFileExtension("ipc.json"),2);return true;};
                booth->openAudio();
                struct Checks{bool retry=false,routeError=false,cleared=false;};
                auto checks=std::make_shared<Checks>();
                const auto started=Time::getMillisecondCounterHiRes();
                testTimer=std::make_unique<CallbackTimer>();
                testTimer->action=[this,booth,out,checks,panelText,openingError,clearedWhenChanged,started]{
                    if(!checks->retry&&!booth->engine.running()){
                        checks->routeError=panelText().contains("Private CUE requires at least four output channels")
                            &&booth->outputDevice.isEnabled()&&booth->routing.isEnabled();
                        booth->routing.setSelectedId(1,dontSendNotification);booth->routing.onChange();
                        checks->cleared=!panelText().contains("Private CUE requires");
                        checks->retry=true;
                        booth->openAudio();
                    }
                    const bool ready=checks->retry&&booth->audioReady&&panelText().startsWith("Audio ready");
                    if(!ready&&Time::getMillisecondCounterHiRes()-started<10000)return;
                    booth->stopAudio();testTimer->stopTimer();
                    const bool ok=openingError&&clearedWhenChanged&&checks->routeError&&checks->cleared&&ready;
                    syzygy::writeJson(out,syzygy::object({{"status",ok?"PASS":"FAIL"},{"errorSurvivesPanelReopen",openingError},
                        {"changingRouteClearsError",clearedWhenChanged&&checks->cleared},{"unsupportedRouteVisible",checks->routeError},
                        {"stereoRetryReady",ready},{"audioDeviceOpened",false}}));
                    if(!ok)setApplicationReturnValue(1);
                    quit();
                };
                testTimer->startTimer(15);return;
            }else if(action=="set"){
                booth->outputNames={other,wanted};booth->updateOutputChoices();
                booth->outputDevice.setSelectedId(3,dontSendNotification);booth->outputDevice.onChange();
                booth->routing.setSelectedId(2,dontSendNotification);booth->routing.onChange();
                pass=booth->audioPreferences.device==wanted&&booth->audioPreferences.privateCue;
            }else if(action=="reopen"){
                int starts=0;
                booth->audioStarter=[&starts]{++starts;return true;};
                booth->outputNames={other};booth->updateOutputChoices();booth->refreshAudioSummary();
                missingBlocked=!booth->openAudio()&&starts==0&&!booth->outputChoiceAvailable
                    &&booth->outputDevice.getText().contains(wanted)&&booth->status.getText().containsIgnoreCase("unavailable");
                booth->outputNames={wanted,other};booth->updateOutputChoices();booth->refreshAudioSummary();
                reconnected=booth->openAudio()&&starts==1&&booth->outputDevice.getText()==wanted
                    &&booth->outputDevice.getSelectedId()==2&&booth->routing.getSelectedId()==2;
                booth->outputNames={other};booth->updateOutputChoices();
                booth->outputDevice.setSelectedId(1,dontSendNotification);booth->outputDevice.onChange();
                defaultAllowed=booth->openAudio()&&starts==2&&booth->audioPreferences.device.isEmpty();
                booth->audioStarter={};
                pass=missingBlocked&&reconnected&&defaultAllowed;
            }else if(action=="default"){
                pass=booth->outputChoiceAvailable&&booth->outputDevice.getSelectedId()==1
                    &&booth->audioPreferences.device.isEmpty()&&booth->routing.getSelectedId()==2;
            }else if(action=="invalid"){
                pass=booth->outputChoiceAvailable&&booth->outputDevice.getSelectedId()==1
                    &&booth->audioPreferences.device.isEmpty()&&booth->routing.getSelectedId()==3;
            }
            syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"missingBlocked",missingBlocked},
                {"reconnected",reconnected},{"defaultAllowed",defaultAllowed},{"audioDeviceOpened",false}}));
            if(!pass)setApplicationReturnValue(1);
            quit();return;
        }
        if(args.size()==4&&args[0]=="--solo-cue-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());
            const File out(args[1]),source(args[2]);
            const bool edit=args[3]=="edit";
            const auto colour=syzygy::object({{"r",17},{"g",89},{"b",132}});
            Array<var> imported;
            for(int slot=1;slot<=3;++slot)
                imported.add(syzygy::object({{"hotCue",slot},{"timeSec",static_cast<double>(slot)},
                    {"comment","Fixture cue "+String(slot)},{"color",colour}}));
            const auto prep=syzygy::object({{"prepared",true},{"bpm",120},{"firstBeatSec",0.},{"hotCues",imported}});
            auto stage=std::make_shared<int>(0);
            const auto finish=[this,out](bool pass,bool reload){
                syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"sameProcessReload",reload},{"audioDeviceOpened",false}}));
                if(!pass)setApplicationReturnValue(1);
                quit();
            };
            booth->afterLoad=[booth,source,prep,stage,edit,finish]{
                auto& first=booth->decks[0];
                auto& deck=booth->decks[*stage==0?0:1];
                if(!deck.track){finish(false,false);return;}
                if(deck.analysisInFlight)return;
                if(edit&&*stage==0){
                    if(first.wave.hotCues[0]!=1.||first.wave.hotCues[1]!=2.){finish(false,false);return;}
                    first.quantize.setToggleState(false,dontSendNotification);
                    first.setPosition(4.125);
                    first.activateHot(0,true,false);
                    first.activateHot(1,false,true);
                    *stage=1;
                    booth->load(1,source,prep);
                    return;
                }
                const bool pass=deck.wave.hotCues[0]==4.125&&!deck.wave.hotCues[1]&&deck.wave.hotCues[2]==3.
                    &&deck.hotLabels[0]=="Fixture cue 1"&&deck.hotColors[0]==Colour::fromRGB(17,89,132);
                finish(pass,*stage==1);
            };
            booth->load(0,source,prep);
            return;
        }
       #if defined(SYZYGY_SOURCE_ONLY)
        if(args.size()==3&&args[0]=="--recording-folder-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());
            const File out(args[1]);
            out.getParentDirectory().createDirectory();
            const auto folder=out.getSiblingFile("chosen-takes");
            const auto blocker=out.getSiblingFile("unavailable-folder");
            booth->showRecording();
            auto& panel=*booth->recordingWindow->panel;
            if(args[2]=="reload"){
                const bool pass=booth->recordingFolder==folder&&panel.folderLocation.getText()==folder.getFullPathName()&&panel.resetFolder.isEnabled();
                syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"restoredFolder",panel.folderLocation.getText()},{"audioDeviceOpened",false}}));
                if(!pass)setApplicationReturnValue(1);
                quit();return;
            }
            if(args[2]!="exercise"||blocker.exists()||!blocker.create().wasOk()){
                setApplicationReturnValue(1);quit();return;
            }
            auto track=std::make_shared<Track>();track->pcm=booth->tempRoot.getChildFile("recording-folder-test.f32");
            track->sampleRate=48000;track->channels=2;track->frames=48000*12;track->duration=12;
            {FileOutputStream pcm(track->pcm);for(int channel=0;channel<2;++channel)for(int i=0;i<track->frames;++i)
                pcm.writeFloat(static_cast<float>(.125*std::sin(2*MathConstants<double>::pi*(channel?660:440)*i/48000)));}
            booth->decks[0].show(track);booth->channels[0].fader.setValue(1,dontSendNotification);
            booth->routing.setSelectedId(1,dontSendNotification);
            booth->startSourceSoftware();
            struct Checks{
                int stage=0;
                bool openingError=false,locked=false,reset=false,saved=false;
                bool priorTakeVisible=false,priorTakeUnchanged=false,newOpeningErrorVisible=false;
                std::atomic_bool faultApplied{false};
                bool missingFailure=false,truncatedFailure=false;
                File take;
                var recording,missing,truncated;
                MemoryBlock savedBytes;
            };
            auto checks=std::make_shared<Checks>();const auto began=Time::getMillisecondCounterHiRes();
            testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,folder,blocker,checks,began]{
                auto& panel=*booth->recordingWindow->panel;
                const auto missing=folder.getChildFile("unavailable-after-stop.wav");
                const auto truncated=folder.getChildFile("truncated-after-stop.wav");
                const auto retry=folder.getChildFile("retry-after-finalization.wav");
                if(checks->stage==0&&booth->audioReady&&booth->decks[0].engineReady){
                    booth->decks[0].play.onClick();booth->setRecordingFolder(blocker);booth->recordButton.onClick();++checks->stage;
                }else if(checks->stage==1&&!booth->recordOpening&&!booth->lastRecordingReport.isVoid()){
                    checks->openingError=booth->lastRecordingReport["openingFailed"]==var(true)&&booth->audioReady
                        &&booth->decks[0].playing&&panel.status.getText()=="Recording could not start";
                    booth->setRecordingFolder(folder);booth->recordButton.onClick();++checks->stage;
                }else if(checks->stage==2&&booth->recording){
                    checks->locked=!panel.chooseFolder.isEnabled()&&!panel.resetFolder.isEnabled()&&!booth->setRecordingFolder(blocker);
                    ++checks->stage;
                }else if(checks->stage==3&&booth->engine.recorder.framesAccepted()>=24000){
                    booth->recordButton.onClick();++checks->stage;
                }else if(checks->stage==4&&!booth->recordFinalizing){
                    checks->recording=booth->lastRecordingReport;
                    checks->take=booth->recordingFile;
                    checks->saved=checks->recording["status"].toString()=="PASS"&&checks->take.getParentDirectory()==folder
                        &&checks->take.loadFileAsData(checks->savedBytes)&&panel.hasFile&&panel.take==checks->take;
                    panel.resetFolder.onClick();
                    checks->reset=booth->recordingFolder==File{}&&!panel.resetFolder.isEnabled()&&panel.take==checks->take;
                    booth->setRecordingFolder(blocker);booth->recordButton.onClick();++checks->stage;
                }else if(checks->stage==5&&!booth->recordOpening&&!booth->lastRecordingReport.isVoid()){
                    MemoryBlock onDisk;
                    checks->priorTakeUnchanged=checks->take.loadFileAsData(onDisk)&&onDisk==checks->savedBytes;
                    checks->priorTakeVisible=panel.take==checks->take&&panel.reveal.isEnabled();
                    checks->newOpeningErrorVisible=booth->lastRecordingReport["openingFailed"]==var(true)
                        &&panel.status.getText()=="Recording could not start"&&booth->audioReady&&booth->decks[0].playing;
                    booth->setRecordingFolder(folder);
                    booth->startRecording(missing);checks->stage=6;
                }else if((checks->stage==6||checks->stage==8)&&booth->recording&&booth->engine.recorder.framesAccepted()>=4800){
                    const bool move=checks->stage==6;
                    const auto file=move?missing:truncated;
                    checks->faultApplied=false;
                    booth->recordingJobs.addJob(new Job([booth,checks,file,move]{
                        booth->engine.recorder.stop();
                        if(move){
                            checks->faultApplied=file.moveFileTo(file.getSiblingFile("detached-copy.wav"));
                        }else{
                            // Lose a complete frame while leaving the writer's header unchanged.
                            FileOutputStream stream(file,0);
                            checks->faultApplied=stream.openedOk()&&stream.getPosition()>syzygy::recordingWave::headerBytes
                                &&stream.setPosition(stream.getPosition()-syzygy::recordingWave::frameBytes)&&stream.truncate().wasOk();
                        }
                    }),true);
                    booth->recordButton.onClick();++checks->stage;
                }else if((checks->stage==7||checks->stage==9)&&!booth->recordFinalizing){
                    const bool moved=checks->stage==7;
                    const auto& report=booth->lastRecordingReport;
                    const bool reported=checks->faultApplied&&report["status"]==var("FAIL")
                        &&report["takeIncomplete"]==var(true)&&report["lossCountKnown"]==var(false)
                        &&report["sourceInterrupted"]==var(false)&&static_cast<int64>(report["writtenFrames"])>=4800
                        &&panel.status.getText()=="Incomplete take"&&panel.take==(moved?missing:truncated)
                        &&panel.reveal.isEnabled()!=moved&&booth->audioReady&&booth->engine.snapshot().decks[0].playing;
                    if(moved){
                        checks->missing=report.clone();checks->missingFailure=reported;
                        booth->startRecording(truncated);
                    }else{
                        checks->truncated=report.clone();checks->truncatedFailure=reported;
                        booth->startRecording(retry);
                    }
                    ++checks->stage;
                }else if(checks->stage==10&&booth->recording&&booth->engine.recorder.framesAccepted()>=4800){
                    booth->recordButton.onClick();++checks->stage;
                }else if(checks->stage==11&&!booth->recordFinalizing){
                    const auto& report=booth->lastRecordingReport;
                    const bool retrySaved=report["status"]==var("PASS")&&static_cast<int64>(report["writtenFrames"])>=4800
                        &&panel.status.getText()=="Take saved"&&panel.take==retry&&panel.reveal.isEnabled()&&retry.existsAsFile();
                    const bool pass=checks->openingError&&checks->locked&&checks->reset&&checks->saved
                        &&checks->priorTakeUnchanged&&checks->priorTakeVisible&&checks->newOpeningErrorVisible
                        &&checks->missingFailure&&checks->truncatedFailure&&retrySaved;
                    syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"openingErrorPreservesPlayback",checks->openingError},
                        {"folderChangeLockedDuringTake",checks->locked},{"defaultResetKeepsLastTake",checks->reset},
                        {"priorTakeVisibleAfterFailure",checks->priorTakeVisible},{"priorTakeBytesUnchanged",checks->priorTakeUnchanged},
                        {"newOpeningErrorVisible",checks->newOpeningErrorVisible},{"take",checks->take.getFullPathName()},
                        {"missingFinalFileReported",checks->missingFailure},{"shortFinalFileReported",checks->truncatedFailure},
                        {"retryAfterFinalizationFailure",retrySaved},{"missingReport",checks->missing},{"truncatedReport",checks->truncated},
                        {"retryReport",report},
                        {"recording",checks->recording},{"audioDeviceOpened",false}}));
                    testTimer->stopTimer();if(!pass)setApplicationReturnValue(1);quit();return;
                }
                if(Time::getMillisecondCounterHiRes()-began>10000){
                    syzygy::writeJson(out,syzygy::object({{"status","FAIL"},{"stage",checks->stage}}));
                    testTimer->stopTimer();setApplicationReturnValue(1);quit();
                }
            };
            testTimer->startTimer(20);return;
        }
        if(args.size()==2&&(args[0]=="--source-pcm-retirement-test"||args[0]=="--source-preparation-test")){
            const File out(args[1]);
            out.getParentDirectory().createDirectory();
            var result;
            try { result=args[0]=="--source-preparation-test"?syzygy::SourcePreparationTest::run():syzygy::SourcePcmRetirementTest::run(); }
            catch(const std::exception& error) { result=syzygy::object({{"status","FAIL"},{"error",String(error.what())}}); }
            syzygy::writeJson(out,result);
            if(result["status"].toString()!="PASS")setApplicationReturnValue(1);
            quit();return;
        }
        if(args.size()==2&&args[0]=="--source-playback-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());
            const File out(args[1]);
            const auto wav=out.withFileExtension("wav");
            const auto interrupted = out.getSiblingFile(out.getFileNameWithoutExtension()+"-interrupted.wav");
            const auto recovered = out.getSiblingFile(out.getFileNameWithoutExtension()+"-recovered.wav");
            const auto dub=out.getSiblingFile(out.getFileNameWithoutExtension()+"-dub.wav");
            if(out.exists()||wav.exists()||interrupted.exists()||recovered.exists()||dub.exists()||out.getParentDirectory().createDirectory().failed()){
                setApplicationReturnValue(1);quit();return;
            }
            for(std::size_t i=0;i<2;++i){
                auto track=std::make_shared<Track>();
                track->pcm=booth->tempRoot.getChildFile(i?"source-test-b.f32":"source-test-a.f32");
                // Keep the source signal present through the 12-second acceptance window.
                constexpr int fixtureSeconds=20;
                track->sampleRate=48000;track->duration=fixtureSeconds;
                track->frames=48000*fixtureSeconds;track->channels=2;
                track->grid={120,0,{},false};track->bpm=120;
                const std::array<float,2> signal=i?std::array<float,2>{.25f,.375f}:std::array<float,2>{.125f,-.0625f};
                {
                    FileOutputStream file(track->pcm);
                    for(auto sample:signal)for(int n=0;n<track->frames;++n)file.writeFloat(sample);
                }
                booth->decks[i].show(track);
                booth->channels[i].fader.setValue(i?0:1,dontSendNotification);
                booth->mt[i].setToggleState(false,dontSendNotification);
            }
            booth->routing.setSelectedId(2,dontSendNotification);
            booth->master.setValue(0,dontSendNotification);
            booth->phonesLevel.setValue(1,dontSendNotification);
            booth->phonesMix.setValue(0,dontSendNotification);
            booth->audioStarter=[booth]{return booth->startSourceSoftware();};
            booth->showRecording();
            booth->decks[0].play.onClick();
            struct Checks {
                int step=0;
                bool recorded=false,privateCue=false,channelMeters=false,seek=false,loop=false,tempo=false,nudge=false,scratch=false,echo=false,pingPong=false,spiral=false,waited=false,timed=false;
                int64 frames=0;
                double pausedPosition=0;
                int64 pauseIssued=0,pauseDeadline=0;
                var interruptedRecording;
                bool recoveredRecording=false,colorFilter=false,colorSweep=false,colorNeutral=false,colorCrush=false,colorNoise=false,colorSpace=false,colorDub=false,beatTrans=false;
                unsigned beatRepeats=0,beatModulations=0;
                bool beatBrake=false,beatReverb=false,beatShimmer=false,beatMobius=false;
                int64 repeatStart=0;
                var recoveredReport;
                bool takeOpeningRejected=false,takeIncompleteVisible=false,takeSavedVisible=false;
            };
            auto checks=std::make_shared<Checks>();
            const auto began=Time::getMillisecondCounterHiRes();
            auto finish=[this,booth,out,checks](bool ok,const String& message){
                testTimer->stopTimer();
                const auto finalState=booth->engine.snapshot();
                const auto finalCue=booth->engine.sourcePhonesPeak();
                booth->stopAudio();
                syzygy::writeJson(out,syzygy::object({{"status",ok?"PASS":"FAIL"},{"message",message},
                    {"step",checks->step},{"audioDeviceOpened",false},{"legacyEngineLaunched",false},
                    {"programmePeak",finalState.programmePeak},{"cuePeak",finalCue},{"mainsPeak",finalState.mainsPeak},
                    {"programmeFrames",finalState.programmeFrames},{"checkStartFrame",checks->repeatStart},
                    {"deckPlaying",finalState.decks[0].playing},{"deckPosition",finalState.decks[0].pos},
                    {"effect",booth->fx.effect.getSelectedId()},{"effectOn",booth->fx.on.getToggleState()},
                    {"privateCueSeparated",checks->privateCue},{"channelMeters",checks->channelMeters},{"seekApplied",checks->seek},
                    {"recordedProgrammeOnly",checks->recorded},{"liveLoopEdit",checks->loop},{"liveMasterTempo",checks->tempo},{"liveNudge",checks->nudge},
                    {"pausedReverseScratch",checks->scratch},{"sourceEcho",checks->echo},{"sourcePingPong",checks->pingPong},{"sourceSpiral",checks->spiral},{"timedWait",checks->waited},{"timedPause",checks->timed},{"wavFrames",checks->frames},{"recording",checks->recoveredReport},
                    {"interruptedRecording",checks->interruptedRecording},{"recoveredRecording",checks->recoveredRecording},
                    {"takeOpeningRejected",checks->takeOpeningRejected},{"takeIncompleteVisible",checks->takeIncompleteVisible},
                    {"takeSavedVisible",checks->takeSavedVisible},
                    {"sourceColorFilter",checks->colorFilter},{"sourceColorSweep",checks->colorSweep},{"sourceColorNeutral",checks->colorNeutral},{"sourceColorCrush",checks->colorCrush},{"sourceColorNoise",checks->colorNoise},{"sourceColorSpace",checks->colorSpace},{"sourceColorDubEcho",checks->colorDub},{"sourceBeatTrans",checks->beatTrans},{"sourceBeatRepeats",static_cast<int>(checks->beatRepeats)},{"sourceBeatModulations",static_cast<int>(checks->beatModulations)},{"sourceBeatBrake",checks->beatBrake},{"sourceBeatReverb",checks->beatReverb},{"sourceBeatShimmer",checks->beatShimmer},{"sourceBeatMobius",checks->beatMobius}}));
                if(!ok)setApplicationReturnValue(1);quit();
            };
            testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,wav,interrupted,recovered,dub,began,checks,finish,
                               observedStep=-1,stepBegan=began]() mutable {
                const auto now=Time::getMillisecondCounterHiRes();
                if(observedStep!=checks->step){observedStep=checks->step;stepBegan=now;}
                const auto state=booth->engine.snapshot();
                const auto phones=booth->engine.sourcePhonesPeak();
                if(!state.error.isEmpty()&&checks->step<20){finish(false,state.error);return;}
                if(now-began>35000||now-stepBegan>5000){
                    finish(false,"Playback check timed out at step "+String(checks->step)+" | "+booth->status.getText());return;
                }
                if(checks->step==0&&state.decks[0].playing&&booth->decks[1].engineReady){
                    const auto path=out.getSiblingFile("existing-take.wav");
                    if(!path.replaceWithText("preserve this file")){finish(false,"Cannot create opening-failure fixture");return;}
                    booth->startRecording(path);
                    checks->step=-1;
                }else if(checks->step==-1&&!booth->recordOpening){
                    const auto& panel=*booth->recordingWindow->panel;
                    checks->takeOpeningRejected=panel.status.getText()=="Recording could not start"&&!panel.reveal.isEnabled()
                        &&out.getSiblingFile("existing-take.wav").loadFileAsString()=="preserve this file";
                    if(!checks->takeOpeningRejected){finish(false,"Take panel did not report the rejected destination safely");return;}
                    booth->channels[1].cue.setToggleState(true,dontSendNotification);
                    booth->channels[1].cue.onClick();
                    booth->decks[1].play.onClick();
                    booth->decks[0].seek(.5);
                    checks->step=1;
                }else if(checks->step==1&&state.decks[0].pos>=.5&&state.decks[1].playing
                         &&std::abs(state.programmePeak-.125)<1e-6&&state.mainsPeak==0&&std::abs(phones-.375)<1e-6){
                    checks->channelMeters=std::abs(state.channelPeaks[0]-.125)<1e-6
                        &&state.channelPeaks[1]==0&&state.channelPeaks[2]==0&&state.channelPeaks[3]==0
                        &&std::abs(state.channelInputs[0]-.125)<1e-6&&std::abs(state.channelInputs[1]-.375)<1e-6
                        &&state.channelInputs[2]==0&&state.channelInputs[3]==0;
                    if(!checks->channelMeters){
                        finish(false,"Pre-Level inputs "+String(state.channelInputs[0],4)+"/"+String(state.channelInputs[1],4)
                            +" and post-Level outputs "+String(state.channelPeaks[0],4)+"/"+String(state.channelPeaks[1],4)
                            +" did not match the fixture");
                        return;
                    }
                    // The UI update and its probe timer may run in either order.
                    if(static_cast<int>(booth->channels[1].fader.getProperties()["signalLevel"])<=0
                        ||static_cast<int>(booth->master.getProperties()["signalLevel"])<=0)return;
                    checks->privateCue=checks->seek=true;
                    booth->startRecording(wav);
                    checks->step=2;
                }else if(checks->step==2&&booth->recording&&booth->engine.recorder.framesAccepted()>=4800){
                    if(booth->recordingWindow->panel->status.getText()!="Recording"){finish(false,"Take status did not show active recording");return;}
                    booth->recordButton.onClick();
                    checks->step=3;
                }else if(checks->step==3&&!booth->recordFinalizing&&!booth->recording){
                    WavAudioFormat format;
                    std::unique_ptr<AudioFormatReader> reader(format.createReaderFor(new FileInputStream(wav),true));
                    if(reader&&reader->numChannels==2&&reader->sampleRate==48000&&reader->lengthInSamples>=4800){
                        checks->frames=reader->lengthInSamples;
                        AudioBuffer<float> audio(2,static_cast<int>(checks->frames));
                        bool clean=reader->read(&audio,0,audio.getNumSamples(),0,true,true);
                        for(int i=0;i<audio.getNumSamples();++i)
                            clean&=std::abs(audio.getSample(0,i)-.125f)<1e-6f
                                &&std::abs(audio.getSample(1,i)+.0625f)<1e-6f;
                        checks->recorded=clean&&booth->lastRecordingReport["status"].toString()=="PASS";
                    }
                    if(!checks->recorded){finish(false,"Recorded samples differed from programme");return;}
                    auto& deck=booth->decks[0];
                    deck.wave.loopStart=.50;
                    deck.wave.loopEnd=.575;
                    deck.wave.loopActive=true;
                    deck.sendLoop();
                    checks->step=4;
                }else if(checks->step==4&&state.decks[0].playing&&state.decks[0].pos>=.50&&state.decks[0].pos<.575){
                    booth->decks[0].reloop();
                    checks->step=5;
                }else if(checks->step==5&&state.decks[0].playing&&state.decks[0].pos>=.625&&state.decks[0].pos<.75){
                    checks->loop=true;
                    booth->rate[0].setValue(1.06,sendNotificationSync);
                    booth->mt[0].setToggleState(true,dontSendNotification);
                    booth->mt[0].onClick();
                    checks->step=6;
                }else if(checks->step==6&&state.decks[0].playing&&booth->engine.sourceClassicActive(0)){
                    booth->mt[0].setToggleState(false,dontSendNotification);
                    booth->mt[0].onClick();
                    checks->step=7;
                }else if(checks->step==7&&state.decks[0].playing&&!booth->engine.sourceClassicActive(0)){
                    checks->tempo=true;
                    booth->decks[0].nudge(1,true);
                    checks->step=8;
                }else if(checks->step==8&&state.decks[0].playing&&booth->engine.sourceJogging(0)){
                    booth->decks[0].nudge(1,false);
                    checks->step=9;
                }else if(checks->step==9&&state.decks[0].playing&&!booth->engine.sourceJogging(0)){
                    checks->nudge=true;
                    booth->decks[0].play.onClick();
                    checks->step=10;
                }else if(checks->step==10&&!state.decks[0].playing&&state.programmePeak==0&&phones>.3){
                    checks->pausedPosition=state.decks[0].pos;
                    booth->decks[0].jog.input(-2,true,Time::getMillisecondCounterHiRes(),true);
                    checks->step=11;
                }else if(checks->step==11&&!state.decks[0].playing&&booth->engine.sourceJogging(0)
                         &&state.decks[0].pos<checks->pausedPosition-.015&&state.programmePeak>.05){
                    checks->scratch=true;
                    booth->decks[0].jog.end(Time::getMillisecondCounterHiRes(),true);
                    checks->step=12;
                }else if(checks->step==12&&!booth->engine.sourceJogging(0)&&state.programmePeak==0){
                    booth->decks[1].unload.onClick();
                    checks->step=13;
                }else if(checks->step==13&&!booth->decks[1].track&&phones==0){
                    auto& fx=booth->fx;
                    fx.effect.setSelectedId(2,dontSendNotification);
                    fx.beats.setSelectedId(1,dontSendNotification);
                    fx.depth.setValue(.8,dontSendNotification);
                    fx.on.setToggleState(true,dontSendNotification);
                    fx.on.onClick();
                    booth->decks[0].play.onClick();
                    checks->step=14;
                }else if(checks->step==14&&state.decks[0].playing&&state.programmePeak>.19&&state.mainsPeak==0&&phones==0){
                    checks->echo=true;
                    booth->fx.effect.setSelectedId(3,sendNotificationSync);
                    checks->step=15;
                }else if(checks->step==15&&state.programmePeak>.133&&state.programmePeak<.185&&state.mainsPeak==0&&phones==0){
                    checks->pingPong=true;
                    booth->fx.effect.setSelectedId(4,sendNotificationSync);
                    checks->step=16;
                }else if(checks->step==16&&state.programmePeak>.19&&state.mainsPeak==0&&phones==0){
                    checks->spiral=true;
                    checks->pauseIssued=booth->engine.nowNs();
                    checks->pauseDeadline=checks->pauseIssued+400000000;
                    booth->engine.command(syzygy::object({{"t","transport"},{"deck",0},{"pos",state.decks[0].pos},
                        {"rate",1.06},{"playing",false},{"at_ns",checks->pauseDeadline}}));
                    checks->step=17;
                }else if(checks->step==17){
                    // Compare deck state with the render report's time. The
                    // message timer can skip ticks on a busy host.
                    const auto reportedAt=state.decks[0].hostNs;
                    if(reportedAt>=checks->pauseIssued+10000000&&reportedAt<checks->pauseDeadline-10000000){
                        if(!state.decks[0].playing){finish(false,"Timed pause fired early");return;}
                        checks->waited=true;
                    }
                    if(checks->waited&&reportedAt>=checks->pauseDeadline+10000000&&!state.decks[0].playing){
                        checks->timed=true;
                        booth->fx.on.setToggleState(false,dontSendNotification);
                        booth->fx.on.onClick();
                        booth->decks[0].transport(.6,true,false);
                        checks->step=18;
                    }
                // The preceding effect can still contribute a small tail. This
                // gate only arms the interruption test. The recovered WAV is
                // checked sample-for-sample against the dry signal in step 23.
                }else if(checks->step==18&&state.decks[0].playing&&std::abs(state.programmePeak-.125)<1e-5
                         &&state.mainsPeak==0&&phones==0){
                    booth->startRecording(interrupted);
                    checks->step=19;
                }else if(checks->step==19&&booth->recording&&booth->engine.recorder.framesAccepted()>=4800){
                    if(!booth->engine.interruptSoftwareOutputForTest()){finish(false,"Could not interrupt software output");return;}
                    checks->step=20;
                }else if(checks->step==20&&!booth->engine.running()&&!booth->recording&&!booth->recordFinalizing){
                    checks->interruptedRecording=booth->lastRecordingReport;
                    const auto& report=checks->interruptedRecording;
                    if(booth->outputChoiceProblem()!="Audio output stopped. Check AUDIO and press PLAY to retry."){
                        finish(false,"Audio controls did not retain the stopped-output reason after finalizing the take");return;
                    }
                    if(report["status"].toString()!="FAIL"||report["sourceInterrupted"]!=var(true)
                       ||report["takeIncomplete"]!=var(true)||report["lossCountKnown"]!=var(false)
                       ||static_cast<int64>(report["writtenFrames"])<4800||!booth->decks[0].track
                       ||booth->decks[0].playing||!booth->routing.isEnabled()){
                        finish(false,"Output interruption did not finalize an incomplete take and leave the deck ready to retry");return;
                    }
                    booth->recordingWindow->closeButtonPressed();
                    booth->status.setText("Unrelated booth message",dontSendNotification);
                    booth->showRecording();
                    auto& panel=*booth->recordingWindow->panel;
                    checks->takeIncompleteVisible=panel.status.getText()=="Incomplete take"&&panel.reveal.isEnabled()
                        &&panel.take==interrupted&&panel.location.getText()==interrupted.getFullPathName()
                        &&panel.detail.getText().containsIgnoreCase("interrupted")
                        &&panel.detail.getText().contains("Total audio loss is unknown.");
                    if(!checks->takeIncompleteVisible){finish(false,"Take panel lost the incomplete take after reopening");return;}
                    {
                        FileOutputStream screenshot(out.getSiblingFile("take-incomplete.png"));
                        PNGImageFormat().writeImageToStream(panel.createComponentSnapshot(panel.getLocalBounds()),screenshot);
                    }
                    booth->decks[0].play.onClick();
                    checks->step=21;
                }else if(checks->step==21&&booth->audioReady&&state.decks[0].playing
                         &&std::abs(state.programmePeak-.125)<1e-6&&state.mainsPeak==0&&phones==0){
                    booth->startRecording(recovered);
                    checks->step=22;
                }else if(checks->step==22&&booth->recording&&booth->engine.recorder.framesAccepted()>=4800){
                    booth->recordButton.onClick();
                    checks->step=23;
                }else if(checks->step==23&&!booth->recording&&!booth->recordFinalizing){
                    WavAudioFormat format;
                    std::unique_ptr<AudioFormatReader> reader(format.createReaderFor(new FileInputStream(recovered),true));
                    const auto report=booth->lastRecordingReport;
                    checks->recoveredRecording=reader&&reader->numChannels==2&&reader->sampleRate==48000
                        &&reader->lengthInSamples>=4800&&reader->lengthInSamples==static_cast<int64>(report["writtenFrames"])
                        &&report["status"].toString()=="PASS"&&report["sourceInterrupted"]==var(false)
                        &&report["takeIncomplete"]==var(false)&&report["lossCountKnown"]==var(true)
                        &&static_cast<int64>(report["acceptedFrames"])==static_cast<int64>(report["writtenFrames"])
                        &&static_cast<int64>(report["rejectedFrames"])==0&&static_cast<int64>(report["droppedFrames"])==0;
                    if(checks->recoveredRecording){
                        AudioBuffer<float> audio(2,static_cast<int>(reader->lengthInSamples));
                        checks->recoveredRecording=reader->read(&audio,0,audio.getNumSamples(),0,true,true);
                        for(int i=0;i<audio.getNumSamples();++i)
                            checks->recoveredRecording&=std::abs(audio.getSample(0,i)-.125f)<1e-6f
                                &&std::abs(audio.getSample(1,i)+.0625f)<1e-6f;
                    }
                    checks->recoveredReport=report;
                    if(!checks->recoveredRecording){finish(false,"Recovered recording differs from dry programme");return;}
                    auto& panel=*booth->recordingWindow->panel;
                    checks->takeSavedVisible=panel.status.getText()=="Take saved"&&panel.reveal.isEnabled()
                        &&panel.take==recovered&&panel.location.getText()==recovered.getFullPathName();
                    if(!checks->takeSavedVisible){finish(false,"Take panel did not show the saved retry");return;}
                    {
                        FileOutputStream screenshot(out.getSiblingFile("take-saved.png"));
                        PNGImageFormat().writeImageToStream(panel.createComponentSnapshot(panel.getLocalBounds()),screenshot);
                    }
                    booth->channels[0].cue.setToggleState(true,dontSendNotification);
                    booth->channels[0].cue.onClick();
                    booth->fx.color.applyControl("scfx.type",5);
                    booth->applySoundColorFx();
                    booth->channels[0].filter.setValue(1,sendNotificationSync);
                    checks->step=24;
                }else if(checks->step==24&&state.decks[0].playing&&state.programmePeak<.001&&phones<.001){
                    checks->colorFilter=true;
                    booth->fx.color.select[3].onClick();
                    booth->channels[0].filter.setValue(0,sendNotificationSync);
                    checks->step=25;
                }else if(checks->step==25&&state.programmePeak>.11&&phones>.11){
                    booth->channels[0].filter.setValue(1,sendNotificationSync);
                    checks->step=26;
                }else if(checks->step==26&&state.programmePeak<.001&&phones<.001){
                    checks->colorSweep=true;
                    booth->channels[0].filter.setValue(.5,sendNotificationSync);
                    checks->step=27;
                }else if(checks->step==27&&std::abs(state.programmePeak-.125)<1e-6&&std::abs(phones-.125)<1e-6&&state.mainsPeak==0){
                    checks->colorNeutral=true;
                    booth->fx.color.select[2].onClick();
                    booth->channels[0].filter.setValue(1,sendNotificationSync);
                    checks->step=28;
                }else if(checks->step==28&&state.decks[0].playing&&state.programmePeak<.001&&phones<.001){
                    checks->colorCrush=true;
                    booth->fx.color.select[4].onClick();
                    booth->fx.color.parameter.setValue(.5,sendNotificationSync);
                    booth->channels[0].filter.setValue(.75,sendNotificationSync);
                    checks->step=29;
                }else if(checks->step==29&&state.programmePeak>.16&&phones>.16&&state.mainsPeak==0){
                    checks->colorNoise=true;
                    booth->fx.color.parameter.setValue(0,sendNotificationSync);
                    checks->step=30;
                }else if(checks->step==30&&std::abs(state.programmePeak-.125)<1e-6&&std::abs(phones-.125)<1e-6){
                    booth->fx.color.select[0].onClick();
                    booth->fx.color.parameter.setValue(.5,sendNotificationSync);
                    booth->channels[0].filter.setValue(0,sendNotificationSync);
                    checks->step=31;
                }else if(checks->step==31&&std::abs(state.programmePeak-.125)>.002&&std::abs(state.programmePeak-phones)<1e-6){
                    checks->colorSpace=true;
                    booth->channels[0].filter.setValue(.5,sendNotificationSync);
                    booth->fx.color.select[1].onClick();
                    booth->startRecording(dub);
                    checks->step=32;
                }else if(checks->step==32&&booth->recording&&booth->engine.recorder.framesAccepted()>=960){
                    booth->channels[0].filter.setValue(1,sendNotificationSync);
                    checks->step=33;
                }else if(checks->step==33&&booth->engine.recorder.framesAccepted()>=14400){
                    checks->colorDub=std::abs(phones-.125)<1e-6&&state.mainsPeak==0;
                    booth->recordButton.onClick();
                    checks->step=34;
                }else if(checks->step==34&&!booth->recording&&!booth->recordFinalizing){
                    WavAudioFormat format;
                    std::unique_ptr<AudioFormatReader> reader(format.createReaderFor(new FileInputStream(dub),true));
                    const auto report=booth->lastRecordingReport;
                    if(!reader||reader->numChannels!=2||reader->lengthInSamples!=static_cast<int64>(report["writtenFrames"])
                       ||report["status"].toString()!="PASS"){finish(false,"Dub programme WAV incomplete");return;}
                    AudioBuffer<float> audio(2,static_cast<int>(reader->lengthInSamples));
                    checks->colorDub&=reader->read(&audio,0,audio.getNumSamples(),0,true,true)
                        &&audio.getMagnitude(0,0,audio.getNumSamples())>.18f;
                    if(!checks->colorDub){finish(false,"Dub programme differs from dry CUE");return;}
                    booth->channels[0].filter.setValue(.5,sendNotificationSync);
                    booth->fx.effect.setSelectedId(11,sendNotificationSync);
                    booth->fx.beats.setSelectedId(3,sendNotificationSync);
                    booth->fx.depth.setValue(1,sendNotificationSync);
                    booth->fx.on.setToggleState(true,dontSendNotification);
                    booth->fx.on.onClick();
                    checks->step=35;
                }else if(checks->step==35&&state.programmePeak<.01&&std::abs(phones-.125)<1e-6){
                    checks->step=36;
                }else if(checks->step==36&&std::abs(state.programmePeak-.125)<1e-4&&std::abs(phones-.125)<1e-6&&state.mainsPeak==0){
                    checks->beatTrans=true;
                    checks->step=37;
                }else if(checks->step==37){
                    constexpr std::array modes{5,12,16};
                    booth->channels[0].fader.setValue(1,sendNotificationSync);
                    booth->fx.on.setToggleState(false,dontSendNotification);
                    booth->fx.on.onClick();
                    booth->fx.effect.setSelectedId(modes[checks->beatRepeats],sendNotificationSync);
                    checks->repeatStart=state.programmeFrames;
                    checks->step=41;
                }else if(checks->step==41&&state.programmeFrames>=checks->repeatStart+960){
                    // Freeze the settled level, after the channel open ramp.
                    booth->fx.on.setToggleState(true,dontSendNotification);
                    booth->fx.on.onClick();
                    checks->repeatStart=state.programmeFrames;
                    checks->step=38;
                }else if(checks->step==38&&state.programmeFrames>=checks->repeatStart+18000){
                    booth->channels[0].fader.setValue(0,sendNotificationSync);
                    checks->repeatStart=state.programmeFrames;
                    checks->step=39;
                }else if(checks->step==39&&state.programmeFrames>=checks->repeatStart+4800){
                    const bool repeatAudible=state.programmePeak>.11&&state.programmePeak<.14;
                    if(repeatAudible&&std::abs(phones-.125)<1e-6&&state.mainsPeak==0){
                        booth->fx.on.setToggleState(false,dontSendNotification);
                        booth->fx.on.onClick();
                        checks->step=40;
                    }else if(state.programmeFrames>=checks->repeatStart+12000){
                        finish(false,"Beat repeat or CUE level mismatch. Programme "+String(state.programmePeak,6)
                                     +" | CUE "+String(phones,6)+" | Mains "+String(state.mainsPeak,6));return;
                    }
                }else if(checks->step==40&&state.programmePeak<.001&&std::abs(phones-.125)<1e-6){
                    if(++checks->beatRepeats==3){
                        booth->channels[0].fader.setValue(1,sendNotificationSync);
                        booth->fx.effect.setSelectedId(8,sendNotificationSync);
                        booth->fx.on.setToggleState(true,dontSendNotification);
                        booth->fx.on.onClick();
                        checks->step=42;
                    }else checks->step=37;
                }else if(checks->step==42&&std::abs(state.programmePeak-.35227272)<.001
                         &&std::abs(phones-.125)<1e-6&&state.mainsPeak==0){
                    ++checks->beatModulations;
                    booth->fx.effect.setSelectedId(9,sendNotificationSync);
                    checks->step=43;
                }else if(checks->step==43&&std::abs(state.programmePeak-.28125)<.001
                         &&std::abs(phones-.125)<1e-6&&state.mainsPeak==0){
                    ++checks->beatModulations;
                    booth->fx.on.setToggleState(false,dontSendNotification);
                    booth->fx.on.onClick();
                    checks->step=44;
                }else if(checks->step==44&&std::abs(state.programmePeak-.125)<1e-6
                         &&std::abs(phones-.125)<1e-6&&state.mainsPeak==0){
                    booth->fx.effect.setSelectedId(14,sendNotificationSync);
                    booth->fx.beats.setSelectedId(3,sendNotificationSync);
                    booth->fx.time.setValue(.5,sendNotificationSync);
                    booth->fx.depth.setValue(.15,sendNotificationSync);
                    booth->fx.on.setToggleState(true,dontSendNotification);
                    booth->fx.on.onClick();
                    checks->step=45;
                }else if(checks->step==45&&state.decks[0].playing&&state.programmePeak<1e-5
                         &&std::abs(phones-.125)<1e-6&&state.mainsPeak==0){
                    checks->pausedPosition=state.decks[0].pos;
                    booth->fx.on.setToggleState(false,dontSendNotification);
                    booth->fx.on.onClick();
                    checks->step=46;
                }else if(checks->step==46&&state.decks[0].playing&&state.decks[0].pos>checks->pausedPosition
                         &&std::abs(state.programmePeak-.125)<1e-6&&std::abs(phones-.125)<1e-6&&state.mainsPeak==0){
                    checks->beatBrake=true;
                    booth->fx.effect.setSelectedId(6,sendNotificationSync);
                    booth->fx.depth.setValue(1,sendNotificationSync);
                    booth->fx.on.setToggleState(true,dontSendNotification);
                    booth->fx.on.onClick();
                    checks->repeatStart=state.programmeFrames;
                    checks->step=47;
                }else if(checks->step==47&&state.programmeFrames>=checks->repeatStart+14400
                         &&std::abs(phones-.125)<1e-6&&state.programmePeak<.1){
                    booth->channels[0].fader.setValue(0,sendNotificationSync);
                    booth->fx.on.setToggleState(false,dontSendNotification);
                    booth->fx.on.onClick();
                    checks->repeatStart=state.programmeFrames;
                    checks->step=48;
                }else if(checks->step==48&&state.programmeFrames>=checks->repeatStart+4800
                         &&state.programmePeak>1e-5&&state.programmePeak<.04
                         &&std::abs(phones-.125)<1e-6&&state.mainsPeak==0){
                    checks->beatReverb=true;
                    booth->fx.effect.setSelectedId(7,sendNotificationSync);
                    booth->channels[0].fader.setValue(1,sendNotificationSync);
                    booth->fx.on.setToggleState(true,dontSendNotification);
                    booth->fx.on.onClick();
                    checks->repeatStart=state.programmeFrames;
                    checks->step=49;
                }else if(checks->step==49&&state.programmeFrames>=checks->repeatStart+14400
                         &&std::abs(phones-.125)<1e-6&&state.programmePeak>.13){
                    booth->channels[0].fader.setValue(0,sendNotificationSync);
                    booth->fx.on.setToggleState(false,dontSendNotification);
                    booth->fx.on.onClick();
                    checks->repeatStart=state.programmeFrames;
                    checks->step=50;
                }else if(checks->step==50&&state.programmeFrames>=checks->repeatStart+4800
                         &&state.programmePeak>1e-5&&state.programmePeak<.1
                         &&std::abs(phones-.125)<1e-6&&state.mainsPeak==0){
                    checks->beatShimmer=true;
                    booth->fx.effect.setSelectedId(17,sendNotificationSync);
                    booth->fx.on.setToggleState(true,dontSendNotification);
                    booth->fx.on.onClick();
                    checks->repeatStart=state.programmeFrames;
                    checks->step=51;
                }else if(checks->step==51&&state.programmeFrames>=checks->repeatStart+4800
                         &&state.programmePeak>.05&&state.programmePeak<.5
                         &&std::abs(phones-.125)<1e-6&&state.mainsPeak==0){
                    booth->fx.on.setToggleState(false,dontSendNotification);
                    booth->fx.on.onClick();
                    checks->repeatStart=state.programmeFrames;
                    checks->step=52;
                }else if(checks->step==52&&state.programmeFrames>=checks->repeatStart+4800
                         &&state.programmePeak<1e-6&&std::abs(phones-.125)<1e-6&&state.mainsPeak==0){
                    checks->beatMobius=true;
                    finish(true,"Desktop source playback, recovery, Color FX and Beat effects verified");
                }
            };
            testTimer->startTimer(10);return;
        }
       #endif
        if(args.size()==2&&args[0]=="--wave-raster-tests"){const File out(args[1]);const auto result=waveRasterTests(out);syzygy::writeJson(out.getChildFile("result.json"),result);if(result["status"].toString()!="PASS")setApplicationReturnValue(1);quit();return;}
        if(args.size()==3&&args[0]=="--frame-profile"){
            try{frameProfiler=std::make_unique<FrameProfile>(*static_cast<Booth*>(window->getContentComponent()),File(args[1]),File(args[2]),[this](bool ok){if(!ok)setApplicationReturnValue(1);quit();});}
            catch(const std::exception& e){syzygy::writeJson(File(args[2]),syzygy::object({{"status","FAIL"},{"message",String(e.what())}}));setApplicationReturnValue(1);quit();}return;
        }
        if(args.size()==2&&args[0]=="--wave-window-profile"){
            try{waveWindowProfiler=std::make_unique<WaveWindowProfile>(*static_cast<Booth*>(window->getContentComponent()),File(args[1]),[this](bool ok){if(!ok)setApplicationReturnValue(1);quit();});}
            catch(const std::exception& e){syzygy::writeJson(File(args[1]),syzygy::object({{"status","FAIL"},{"message",String(e.what())},{"audioDeviceOpened",false}}));setApplicationReturnValue(1);quit();}return;
        }
        if(args.size()==2&&args[0]=="--library-window-profile"){
            try{libraryWindowProfiler=std::make_unique<LibraryWindowProfile>(*static_cast<Booth*>(window->getContentComponent()),File(args[1]),[this](bool ok){if(!ok)setApplicationReturnValue(1);quit();});}
            catch(const std::exception& e){syzygy::writeJson(File(args[1]),syzygy::object({{"status","FAIL"},{"message",String(e.what())},{"audioDeviceOpened",false}}));setApplicationReturnValue(1);quit();}return;
        }
        if(args.size()==4&&args[0]=="--library-source-profile"){
            try{librarySourceProfiler=std::make_unique<LibrarySourceProfile>(*static_cast<Booth*>(window->getContentComponent()),File(args[1]),File(args[2]),File(args[3]),[this](bool ok){if(!ok)setApplicationReturnValue(1);quit();});}
            catch(const std::exception& e){syzygy::writeJson(File(args[3]),syzygy::object({{"status","FAIL"},{"message",String(e.what())},{"audioDeviceOpened",false}}));setApplicationReturnValue(1);quit();}return;
        }
        if(args.size()==3&&args[0]=="--shared-mixer-probe"){sharedMixerProbe(File(args[1]),File(args[2]));return;}
        if(args.size()==2&&args[0]=="--auto-cues-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());
            auto fixture=std::make_shared<Track>();
            fixture->identity=String::repeatedString("a",64);
            fixture->grid={120,0,{},true};
            for(size_t beat=0;beat<=128;++beat)
                fixture->grid.beats.push_back(beat<=32?beat*.5:16.+(beat-32)*.625);
            fixture->duration=fixture->grid.beats.back();
            fixture->bands.resize(static_cast<size_t>(fixture->duration*100.)*3);
            for(size_t bin=0;bin<fixture->bands.size()/3;++bin){
                const double beat=fixture->grid.beatAt(bin/100.);
                const int bar=static_cast<int>(beat)/4;
                const bool pulse=beat-std::floor(beat)<.25;
                const int base=bar<9?34:bar<13?11:bar<26?76:36;
                const auto value=static_cast<unsigned char>(base+(pulse?18:0));
                for(size_t band=0;band<3;++band)fixture->bands[bin*3+band]=value;
            }
            Array<var> imported;
            imported.add(syzygy::object({{"hotCue",1},{"timeSec",.375},{"comment","Imported"}}));
            fixture->hotCues=imported;
            fixture->prepared=true;
            auto noDrop=std::make_shared<Track>(*fixture);
            noDrop->identity=String::repeatedString("b",64);
            noDrop->hotCues=var{};
            noDrop->prepared=false;
            std::fill(noDrop->bands.begin(),noDrop->bands.end(),36);
            booth->decks[0].show(fixture);
            booth->decks[1].show(noDrop);
            booth->generateAutoCues(0,true);
            booth->generateAutoCues(1,true);
            const File out(args[1]);
            out.getParentDirectory().createDirectory();
            const double deadline=Time::getMillisecondCounterHiRes()+5000.;
            testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,fixture,out,deadline]{
                auto& deck=booth->decks[0];
                auto& plain=booth->decks[1];
                if((!deck.suggestions[2].isObject()||!plain.suggestions[0].isObject())&&Time::getMillisecondCounterHiRes()<deadline)return;
                testTimer->stopTimer();
                const auto snapshot=deck.suggestions[2];
                const bool detection=static_cast<double>(snapshot["timeSec"])==fixture->grid.timeAt(52.);
                const bool offset=static_cast<double>(deck.suggestions[1]["timeSec"])==fixture->grid.timeAt(20.);
                const bool preserved=deck.hotRecord(0)["comment"].toString()=="Imported"&&deck.wave.hotCues[0]==.375
                    &&deck.suggestions[0].isVoid()&&fixture->hotCues[0]["timeSec"]==var(.375);
                const bool silent= !deck.playing&&!plain.playing&&!deck.wave.hotCues[2]&&plain.suggestions[0].isObject()
                    &&plain.suggestions[1].isVoid()&&plain.suggestions[2].isVoid();
                deck.setPosition(fixture->grid.timeAt(48.));
                const bool countdown=deck.cueCountdown.getText()=="1 bar to C · Drop";
                double requested=-1;
                deck.engineReady=true;
                deck.onTransport=[&requested](double time,bool run,bool jump){
                    if(run&&jump)requested=time;
                    return true;
                };
                const bool audition=deck.auditionSuggestion(snapshot["timeSec"])&&requested==fixture->grid.timeAt(52.);
                deck.onTransport={};
                deck.applyTransportState(requested,false);
                const bool accept=deck.onAcceptSuggestion(2,snapshot)&&deck.onEditSuggestion(2,var{})&&
                    deck.suggestions[2].isVoid()&&deck.hotRecord(2)["comment"].toString()=="Drop";
                const bool conflict=!deck.onAcceptSuggestion(0,snapshot)&&deck.wave.hotCues[0]==.375;
                const bool ok=detection&&offset&&preserved&&silent&&countdown&&audition&&accept&&conflict;
                syzygy::writeJson(out,syzygy::object({{"status",ok?"PASS":"FAIL"},{"irregularDrop",detection},
                    {"variableEightBarOffset",offset},{"importedPreserved",preserved},{"noFalseDropOrAutoplay",silent},
                    {"suggestedCountdown",countdown},{"explicitAuditionCommand",audition},{"acceptedIntoSavedBank",accept},
                    {"occupiedPadConflict",conflict},{"audioDeviceOpened",false},{"midiDeviceOpened",false}}));
                if(!ok)setApplicationReturnValue(1);
                quit();
            };
            testTimer->startTimer(20);
            return;
        }
        if(args.size()==2&&args[0]=="--hot-cue-countdown-test"){
            Deck deck;
            auto track=std::make_shared<Track>();
            track->duration=60;
            track->grid={120,0,{},false};
            Array<var> imported;
            for(const auto& point:std::array<std::pair<int,double>,2>{{{2,32.},{3,16.}}})
                imported.add(syzygy::object({{"hotCue",point.first},{"timeSec",point.second}}));
            track->hotCues=imported;
            deck.show(track);
            const auto before=deck.hotRecord(2);
            const bool earliest=deck.cueCountdown.getText()=="8 bars to Hot Cue C";
            deck.setPosition(16.5);
            const bool seek=deck.cueCountdown.getText()=="8 bars to Hot Cue B";
            deck.grid.setGrid({120,0,{0,.5,1.,1.5,2.,2.75,3.5,4.25,5.,5.75,6.5},true});
            deck.applyHotSlot(1,var{});
            deck.applyHotSlot(2,Deck::cueRecord(5.35,{},Deck::cueColorRecord(Colours::lime),{}));
            deck.setPosition(2.);
            const bool variable=deck.cueCountdown.getText()=="2 bars to Hot Cue C";
            deck.setPosition(4.25);
            const bool offGrid=deck.cueCountdown.getText()=="2 beats to Hot Cue C"&&deck.wave.hotCues[2]==5.35;
            deck.applyLoopState(syzygy::object({{"active",true},{"hasLoop",true},{"start",3.5},{"end",5.},{"beats",2.}}));
            const bool loop=deck.cueCountdown.getText().isEmpty();
            deck.applyHotSlot(0,Deck::cueRecord(3.6,{},Deck::cueColorRecord(Colours::lime),{}));
            const bool wrap=deck.cueCountdown.getText()=="2 beats to Hot Cue A";
            deck.grid.setGrid({});
            const bool noGrid=deck.cueCountdown.getText().isEmpty();
            deck.show(track);
            const bool preserved=deck.hotRecord(2)["timeSec"]==before["timeSec"]&&!deck.playing;
            deck.setPosition(40.);
            const bool past=deck.cueCountdown.getText().isEmpty();
            const bool ok=earliest&&seek&&variable&&offGrid&&loop&&wrap&&noGrid&&preserved&&past;
            syzygy::writeJson(File(args[1]),syzygy::object({{"status",ok?"PASS":"FAIL"},{"cueCBeforeB",earliest},
                {"seek",seek},{"variableGrid",variable},{"offGrid",offGrid},{"blockedByLoop",loop},{"loopWrap",wrap},
                {"hiddenWithoutGrid",noGrid},{"hiddenPastLastCue",past},{"importedBankPreserved",preserved},
                {"audioDeviceOpened",false},{"midiDeviceOpened",false}}));
            if(!ok)setApplicationReturnValue(1);
            quit();return;
        }
        if(args.size()==2&&args[0]=="--musical-loop-boundaries-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());
            const File out(args[1]);out.getParentDirectory().createDirectory();
            Deck deck;
            auto track=std::make_shared<Track>();
            track->duration=7.3;
            track->grid={120,0,{0,.5,1,1.75,2.5,3.25,4,4.75,5.5,6.25,7},true};
            deck.show(track);
            deck.engineReady=true;
            const auto closeEnough=[](double a,double b){return std::abs(a-b)<1e-8;};
            deck.wave.hotCues[0]=1.75;
            deck.hotLoopEnds[0]=4.75;
            deck.activateHot(0);
            const auto recalledBeats=deck.loopBeats;
            const bool recalled=deck.wave.loopActive&&closeEnough(recalledBeats,4)&&closeEnough(deck.wave.position,1.75);
            deck.resizeLoop(.5);
            const bool half=closeEnough(deck.loopBeats,2)&&closeEnough(deck.wave.loopEnd,3.25);
            deck.resizeLoop(2);
            const bool doubled=closeEnough(deck.loopBeats,4)&&closeEnough(deck.wave.loopEnd,4.75);
            deck.reloop();

            deck.quantize.setToggleState(true,dontSendNotification);
            deck.quantizeDivision.setSelectedId(5,dontSendNotification);
            deck.setPosition(7.2);
            deck.activateHot(1);
            const auto tailBar=deck.wave.hotCues[1].value_or(-1);
            const bool snappedTailBar=closeEnough(tailBar,5.5);
            deck.quantizeDivision.setSelectedId(2,dontSendNotification);
            deck.setPosition(5.3);
            deck.activateHot(4);
            const bool inGridFraction=closeEnough(deck.wave.hotCues[4].value_or(-1),5.3125);
            deck.grid.setGrid({120,-.125,{-.125,.375,.875,1.375},true});
            deck.quantizeDivision.setSelectedId(4,dontSendNotification);
            deck.setPosition(.01);
            deck.activateHot(2);
            const auto introBeat=deck.wave.hotCues[2].value_or(-1);
            const bool snappedIntro=closeEnough(introBeat,.375);
            deck.quantizeDivision.setSelectedId(6,dontSendNotification);
            deck.setPosition(.4);
            deck.activateHot(3);
            const bool noEligibleBarKeepsPosition=closeEnough(deck.wave.hotCues[3].value_or(-1),.4);

            deck.grid.setGrid(track->grid);
            deck.quantize.setToggleState(false,dontSendNotification);
            deck.setPosition(6.25);
            deck.startBeatLoop(2);
            const bool refusedTruncated=!deck.wave.loopActive;
            deck.setPosition(5.5);
            deck.startBeatLoop(2);
            const bool validLoop=deck.wave.loopActive&&closeEnough(deck.wave.loopStart,5.5)&&closeEnough(deck.wave.loopEnd,7.)&&closeEnough(deck.loopBeats,2);
            deck.resizeLoop(2);
            const bool refusedTruncatedResize=closeEnough(deck.wave.loopEnd,7.)&&closeEnough(deck.loopBeats,2);
            deck.reloop();
            deck.grid.setGrid({120,0,{},false});
            deck.setPosition(6.9);
            deck.startBeatLoop(1);
            const bool fixedTooLong=!deck.wave.loopActive;
            deck.setPosition(6.8);
            deck.startBeatLoop(1);
            const bool fixedEndsExactly=deck.wave.loopActive&&closeEnough(deck.wave.loopEnd,7.3)&&closeEnough(deck.loopBeats,1);
            deck.reloop();
            deck.quantize.setToggleState(true,dontSendNotification);
            deck.setPosition(2.049);
            deck.chooseBeatLoop(1./16);
            const auto quantizedSixteenthStart=deck.wave.loopStart;
            const bool quantizedSixteenth=deck.wave.loopActive&&closeEnough(quantizedSixteenthStart,2.03125)&&
                closeEnough(deck.wave.loopEnd,2.0625)&&closeEnough(deck.loopBeats,1./16);
            deck.reloop();
            deck.grid.setGrid({120,0,{0,.5,1.2,1.9},true});
            deck.setPosition(.57);
            deck.chooseBeatLoop(1./16);
            const auto variableSixteenthStart=deck.wave.loopStart;
            const bool variableSixteenth=deck.wave.loopActive&&closeEnough(variableSixteenthStart,.54375)&&
                closeEnough(deck.wave.loopEnd,.5875)&&closeEnough(deck.loopBeats,1./16);
            auto& tailDeck=booth->decks[0];
            tailDeck.show(track);
            tailDeck.applyLoopState(syzygy::object({{"active",true},{"hasLoop",true},{"start",6.8},{"end",7.3},{"beats",1.}}));
            tailDeck.applyTransportState(7.2998,true);
            int stopCount=0;
            tailDeck.onTransport=[&](double pos,bool play,bool jump){
                if(!play&&!jump&&pos==track->duration)++stopCount;
                return true;
            };
            booth->stopDeckAtTrackEnd(0);
            const bool tailLoopKeepsPlaying=tailDeck.playing&&stopCount==0;
            auto exitedLoop=tailDeck.loopRecord();
            exitedLoop.getDynamicObject()->setProperty("active",false);
            tailDeck.applyLoopState(exitedLoop);
            booth->stopDeckAtTrackEnd(0);
            const bool naturalEndStillStops=!tailDeck.playing&&stopCount==1;
            tailDeck.onTransport={};
            const bool pass=recalled&&half&&doubled&&snappedTailBar&&snappedIntro&&noEligibleBarKeepsPosition
                &&inGridFraction&&refusedTruncated&&validLoop&&refusedTruncatedResize&&fixedTooLong&&fixedEndsExactly
                &&quantizedSixteenth&&variableSixteenth&&tailLoopKeepsPlaying&&naturalEndStillStops;
            syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"audioDeviceOpened",false},
                {"recalledBeats",recalledBeats},{"variableHotLoop",recalled},{"half",half},{"double",doubled},
                {"tailBarSec",tailBar},{"tailBar",snappedTailBar},{"introBeatSec",introBeat},{"introBeat",snappedIntro},
                {"noEligibleBarKeepsPosition",noEligibleBarKeepsPosition},{"refusedTruncatedLoop",refusedTruncated},
                {"inGridFraction",inGridFraction},{"validLoop",validLoop},{"refusedTruncatedResize",refusedTruncatedResize},
                {"fixedRefusesTruncated",fixedTooLong},{"fixedEndsExactly",fixedEndsExactly},
                {"quantizedSixteenth",quantizedSixteenth},{"quantizedSixteenthStart",quantizedSixteenthStart},
                {"variableSixteenth",variableSixteenth},{"variableSixteenthStart",variableSixteenthStart},
                {"tailLoopKeepsPlaying",tailLoopKeepsPlaying},{"naturalEndStillStops",naturalEndStillStops}}));
            if(!pass)setApplicationReturnValue(1);
            quit();return;
        }
        if(args.size()==2&&args[0]=="--deck-gestures-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();auto t=std::make_shared<Track>();t->pcm=booth->tempRoot.getChildFile("gestures.f32");t->frames=24000*12;t->sampleRate=24000;t->channels=2;t->duration=12;t->grid={120,0,{},false};t->bpm=120;t->identity=String::repeatedString("c",64);t->bands.resize(12*150*3,40);
            const auto loopReplacement=[&]{
                Deck deck,reference;
                deck.setSize(560,350);
                reference.setSize(560,350);
                deck.show(t);
                deck.quantize.setToggleState(false,dontSendNotification);
                deck.setPosition(1.);
                deck.startBeatLoop(2.);
                const bool originalLoopVisible=deck.wave.loopActive&&deck.overview.loopActive&&deck.overview.loopEnd==2.;
                auto next=std::make_shared<Track>();
                next->title="Replacement track";
                next->duration=10;
                next->grid={120,0,{},false};
                next->bpm=120;
                next->bands.resize(10*150*3,75);
                reference.show(next);
                const auto originalMenu=deck.loopSizeMenuCallback();
                deck.show(next);
                originalMenu(1);
                const bool oldMenuIgnored=!deck.wave.loopActive&&deck.loopBeats==2.;
                const auto actual=deck.overview.createComponentSnapshot(deck.overview.getLocalBounds());
                const auto expected=reference.overview.createComponentSnapshot(reference.overview.getLocalBounds());
                bool sameOverview=actual.isValid()&&expected.isValid()&&actual.getBounds()==expected.getBounds();
                for(int y=0;y<actual.getHeight()&&sameOverview;++y)
                    for(int x=0;x<actual.getWidth()&&sameOverview;++x)
                        sameOverview=actual.getPixelAt(x,y)==expected.getPixelAt(x,y);
                const auto loopCleared=[&]{
                    return !deck.hasLoop&&!deck.loopAdjust&&!deck.wave.loopActive&&!deck.overview.loopActive
                        &&deck.wave.loopStart==0.&&deck.wave.loopEnd==0.&&deck.overview.loopStart==0.&&deck.overview.loopEnd==0.
                        &&!deck.wave.loopInMark&&!deck.overview.loopInMark;
                };
                const bool replacementCleared=originalLoopVisible&&loopCleared()&&sameOverview;
                deck.setPosition(3.);
                const bool reloopDisabled=!deck.loop.isEnabled();
                if(deck.loopA.isEnabled())deck.loopA.onClick();
                const bool newLoop=reloopDisabled&&deck.wave.loopActive&&deck.overview.loopActive&&deck.overview.loopStart==3.
                    &&deck.overview.loopEnd==5.&&deck.loopBeats==4.;
                const auto ejectedMenu=deck.loopSizeMenuCallback();
                deck.unload.onClick();
                const bool ejectCleared=newLoop&&loopCleared()&&deck.track==nullptr;
                deck.show(next);
                ejectedMenu(1);
                const bool reopenedMenuIgnored=loopCleared()&&deck.loopBeats==4.;
                const auto currentMenu=deck.loopSizeMenuCallback();
                currentMenu(0);
                const bool cancelPreservesState=loopCleared()&&deck.loopBeats==4.;
                currentMenu(1);
                const bool currentMenuWorks=deck.wave.loopActive&&deck.overview.loopActive
                    &&deck.loopBeats==syzygy::beatLoopSizes.front().beats;
                return syzygy::object({{"replacementCleared",replacementCleared},{"overviewMatchesFreshLoad",sameOverview},
                    {"newLoopUsesNewPosition",newLoop},{"ejectCleared",ejectCleared},{"oldMenuIgnored",oldMenuIgnored},
                    {"reopenedMenuIgnored",reopenedMenuIgnored},{"menuCancelPreservesState",cancelPreservesState},
                    {"currentMenuWorks",currentMenuWorks}});
            }();
            const bool pausedJogPlayhead=[] {
                constexpr int64 submission=1000000000;
                const Booth::PausedJogPlayhead checkpoint{5.487,9,30,submission};
                syzygy::LiveEngine::State telemetry;
                telemetry.positionReports=30;
                auto& sample=telemetry.servoLatest[0];
                sample.trackId=9;sample.correlated=true;sample.jogging=true;sample.position=5.487;
                const bool ignoresOlderMatchingReport=checkpoint.awaiting(telemetry,0,9,submission+1000);
                ++telemetry.positionReports;
                sample.position=5.084;
                const bool ignoresOldPosition=checkpoint.awaiting(telemetry,0,9,submission+2000);
                sample.position=5.487;
                sample.jogging=false;
                const bool ignoresNonJogReport=checkpoint.awaiting(telemetry,0,9,submission+3000);
                sample.jogging=true;
                const bool confirmsNewPosition=!checkpoint.awaiting(telemetry,0,9,submission+3000);
                sample.trackId=8;
                const bool ignoresWrongTrack=checkpoint.awaiting(telemetry,0,9,submission+4000);
                const bool retiresOnReplacement=!checkpoint.awaiting(telemetry,0,10,submission+5000);
                const bool retiresOnTimeout=!checkpoint.awaiting(telemetry,0,9,submission+700000000);
                return ignoresOlderMatchingReport&&ignoresOldPosition&&ignoresNonJogReport&&confirmsNewPosition
                    &&ignoresWrongTrack&&retiresOnReplacement&&retiresOnTimeout;
            }();
            {FileOutputStream pcm(t->pcm);for(int c=0;c<2;++c)for(int i=0;i<t->frames;++i)pcm.writeFloat(static_cast<float>(.04*std::sin(i*2*MathConstants<double>::pi*440/24000)));}booth->decks[0].show(t);booth->startSimulation(out.withFileExtension("ipc.json"));const auto started=Time::getMillisecondCounterHiRes();
            struct Checks{int stage=0;double at=0;uint64_t commands=0;};auto checks=std::make_shared<Checks>();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,checks,loopReplacement,pausedJogPlayhead]{const auto now=Time::getMillisecondCounterHiRes();auto& d=booth->decks[0];if(checks->stage==0&&booth->audioReady&&d.engineReady){d.play.onClick();checks->commands=booth->transportCommands;d.wave.beginAt(100);checks->at=now;checks->stage=1;}
                else if(checks->stage==1&&now-checks->at>35){d.wave.dragTo(120);const bool scrub=d.jog.active()&&d.jog.scratch()&&d.jog.hand<0&&booth->transportCommands==checks->commands;d.wave.endGesture();const bool release=!d.jog.active();
                    d.edit.onClick();const auto origin=d.grid.value.origin;const auto history=d.grid.history.size();d.wave.beginAt(100);d.wave.dragTo(110);d.wave.dragTo(120);const auto expected=origin+20.*8/d.wave.getWidth();const bool grid=d.grid.value.origin==expected&&d.grid.history.size()==history+1&&booth->transportCommands==checks->commands&&!d.jog.active();d.wave.endGesture();d.grid.undo.onClick();const bool undo=d.grid.value.origin==origin;d.edit.onClick();
                    d.transport(1.25,false,true);d.positionNow=[&d]{return d.wave.position;};d.quantize.setToggleState(false,dontSendNotification);d.manualIn();d.setPosition(3.5);d.manualOut();const bool loop=d.wave.loopActive&&d.wave.loopStart==1.25&&d.wave.loopEnd==3.5;
                    d.reloop();d.setPosition(5);d.reloop();const bool reloop=d.wave.loopActive&&d.wave.loopStart==1.25&&d.wave.loopEnd==3.5;d.manualIn();const auto point=d.wave.loopStart;const auto count=booth->transportCommands;d.wave.beginAt(100);d.wave.dragTo(110);d.wave.endGesture();const bool boundary=std::abs(d.wave.loopStart-(point+10.*8/d.wave.getWidth()))<1e-8&&booth->transportCommands==count;d.manualIn();d.reloop();
                    d.grid.setGrid({120,0,{0,.5,1.1,1.9,2.7,3.6},true});d.jumpSize.setSelectedId(3,dontSendNotification);d.setPosition(.8);d.beatJump(1);const bool variable=std::abs(d.wave.position-1.5)<1e-9;d.beatJump(-1);const bool roundTrip=std::abs(d.wave.position-.8)<1e-9;
                    auto& reloaded=booth->decks[1];reloaded.show(d.track);
                    const auto gridFile=booth->gridPath(d.track->soloIdentity());
                    gridFile.getParentDirectory().createDirectory();
                    syzygy::writeJson(gridFile,syzygy::object({{"bpm",120},{"origin",0},{"variable",false}}));
                    const auto writerGate=std::make_shared<WaitableEvent>();
                    booth->saves.addJob(new Job([writerGate]{writerGate->wait(2000);}),true);
                    for(int i=0;i<200;++i){d.grid.value.origin=i*.001;booth->saveGrid(0);}
                    const auto recentOrigin=d.grid.value.origin;
                    const bool coalesced=booth->pendingGridSaves.size()==1;
                    booth->restoreGrid(1);
                    const bool beforeFlush=reloaded.grid.value.origin==recentOrigin&&reloaded.grid.value.variable;
                    booth->flushGridSaves();
                    booth->restoreGrid(1);
                    const bool whileWriting=reloaded.grid.value.origin==recentOrigin&&reloaded.grid.value.variable;
                    const bool diskStillOld=static_cast<double>(syzygy::readJson(gridFile)["origin"])==0.;
                    d.grid.later.onClick();
                    const auto latestGrid=d.grid.value;
                    booth->flushGridSaves();
                    booth->restoreGrid(1);
                    const bool newerWins=reloaded.grid.value.origin==latestGrid.origin&&reloaded.grid.value.beats==latestGrid.beats;
                    writerGate->signal();
                    const bool gesturesPass=scrub&&release&&grid&&undo&&loop&&reloop&&boundary&&variable&&roundTrip;
                    testTimer->stopTimer();
                    auto finish=[this,booth,out,gesturesPass,scrub,release,grid,undo,loop,reloop,boundary,variable,roundTrip,coalesced,beforeFlush,whileWriting,diskStillOld,newerWins,latestGrid,loopReplacement,pausedJogPlayhead]{
                        const bool writesRetired=booth->pendingGridSaves.empty();
                        auto& deck=booth->decks[1];
                        deck.settingGrid=true;
                        deck.grid.setGrid({});
                        deck.settingGrid=false;
                        booth->restoreGrid(1);
                        const bool restoredFromDisk=writesRetired&&deck.grid.value.variable&&
                            std::abs(deck.grid.value.origin-latestGrid.origin)<1.e-9&&deck.grid.value.beats.size()==latestGrid.beats.size()&&
                            std::equal(deck.grid.value.beats.begin(),deck.grid.value.beats.end(),latestGrid.beats.begin(),[](double a,double b){return std::abs(a-b)<1.e-9;});
                        const auto gridFile=booth->gridPath(deck.track->soloIdentity());
                        const auto validGridText=gridFile.loadFileAsString();
                        const syzygy::Grid base{124,.125,{},false};
                        const auto restore=[&]{
                            deck.settingGrid=true;
                            deck.grid.setGrid(base);
                            deck.settingGrid=false;
                            booth->restoreGrid(1);
                        };
                        const std::array malformedGrids{
                            R"({"bpm":128,"origin":null,"variable":false})",
                            R"({"bpm":"128","origin":0.25,"variable":false})",
                            R"({"bpm":128,"origin":0.25,"variable":"true","beats":[0.25,0.75]})",
                            R"({"bpm":128,"origin":0.25,"variable":true,"beats":[null,0.75]})",
                            R"({"bpm":128,"origin":0.25,"variable":true,"beats":[0.25]})",
                            R"({"bpm":128,"origin":0.25,"variable":false,"beats":[0.25,0.75]})",
                            R"({"bpm":128,"origin":0.25,"variable":true,"beats":"0.25,0.75"})",
                            R"({"bpm":128,"origin":1e200,"variable":false})"
                        };
                        int rejectedGrids=0;
                        for(const auto* malformed:malformedGrids){
                            if(!gridFile.replaceWithText(malformed))break;
                            restore();
                            if(deck.grid.value.bpm==base.bpm&&deck.grid.value.origin==base.origin&&
                               !deck.grid.value.variable&&deck.grid.value.beats.empty()&&
                               gridFile.loadFileAsString()==malformed)
                                ++rejectedGrids;
                        }
                        const bool legacyWritten=gridFile.replaceWithText(R"({"bpm":128,"origin":0.25,"variable":false})");
                        restore();
                        const bool restoredConstant=legacyWritten&&deck.grid.value.bpm==128&&
                            deck.grid.value.origin==.25&&!deck.grid.value.variable&&deck.grid.value.beats.empty();
                        const bool savedGridRestored=gridFile.replaceWithText(validGridText);
                        restore();
                        const bool pass=gesturesPass&&coalesced&&beforeFlush&&whileWriting&&diskStillOld&&newerWins
                            &&restoredFromDisk&&rejectedGrids==static_cast<int>(malformedGrids.size())
                            &&restoredConstant&&savedGridRestored&&static_cast<bool>(loopReplacement["replacementCleared"])
                            &&static_cast<bool>(loopReplacement["ejectCleared"])&&static_cast<bool>(loopReplacement["oldMenuIgnored"])
                            &&static_cast<bool>(loopReplacement["reopenedMenuIgnored"])&&static_cast<bool>(loopReplacement["menuCancelPreservesState"])
                            &&static_cast<bool>(loopReplacement["currentMenuWorks"])
                            &&pausedJogPlayhead;
                        {FileOutputStream image(out.withFileExtension("png"));PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),image);}
                        booth->stopAudio();
                        syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"scrubWithoutSeeks",scrub},{"scrubRelease",release},{"gridDragLiveWithoutTransport",grid},{"gridGestureUndo",undo},{"manualLoop",loop},{"reloopRetainsBounds",reloop},{"loopBoundaryDragWithoutSeeks",boundary},{"variableGridJump",variable&&roundTrip},{"gridSavesCoalesced",coalesced},{"recentGridBeforeFlush",beforeFlush},{"recentGridDuringWrite",whileWriting},{"olderGridStillOnDisk",diskStillOld},{"newerGridWins",newerWins},{"restoredLatestGridFromDisk",restoredFromDisk},{"malformedGridFilesRejected",rejectedGrids},{"legacyConstantGridRestored",restoredConstant},{"loopReplacement",loopReplacement},{"pausedJogPlayheadConfirmsCurrentTelemetry",pausedJogPlayhead}}));
                        if(!pass)setApplicationReturnValue(1);
                        quit();
                    };
                    booth->saves.addJob(new Job([finish=std::move(finish)]{MessageManager::callAsync(finish);}),true);
                    checks->stage=2;}
                if(now-started>10000){booth->stopAudio();testTimer->stopTimer();setApplicationReturnValue(1);quit();}};testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--engine-health-tests"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);booth->startSimulation(out.withFileExtension("ipc.json"));
            const auto began=Time::getMillisecondCounterHiRes();auto sent=std::make_shared<bool>(false);testTimer=std::make_unique<CallbackTimer>();testTimer->action=[this,booth,out,began,sent]{
                const auto state=booth->engine.snapshot();if(state.ready&&!*sent){*sent=true;booth->engine.send(syzygy::object({{"t","test-engine-health"}}));}
                if(state.health.starvationEvents==2&&state.health.studioTransitions==3){
                    const auto& health=state.health;const bool counts=health.lostTimeEvents==1&&health.stretchSteps==1&&health.maximumLostMs==3&&health.maximumStarvedMs==12&&health.maximumStretchStepMs==4;
                    const bool studio=health.studioKnown[0]&&!health.studioOn[0]&&!health.studioKnown[1]&&health.studioKnown[3]&&health.studioOn[3];
                    booth->showPerformance();const auto report=booth->performanceWindow->panel->report();FileOutputStream image(out.withFileExtension("png"));PNGImageFormat().writeImageToStream(booth->performanceWindow->panel->createComponentSnapshot(booth->performanceWindow->panel->getLocalBounds()),image);
                    booth->performanceWindow->closeButtonPressed();booth->stopAudio();testTimer->stopTimer();const bool reset=static_cast<int64>(syzygy::EngineHealth{}.report()["starvationEvents"])==0;const bool pass=counts&&studio&&reset;
                    syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"scope","Injected engine IPC through actual native reader and Performance panel; no hardware or audio-quality claim"},{"countsAndBounds",counts},{"studioState",studio},{"defaultReset",reset},{"health",health.report()},{"performance",report},{"automaticTestProfile",temporaryTestProfile.getFullPathName()}}));if(!pass)setApplicationReturnValue(1);quit();return;
                }
                if(Time::getMillisecondCounterHiRes()-began>10000){booth->stopAudio();testTimer->stopTimer();setApplicationReturnValue(1);quit();}
            };testTimer->startTimer(20);return;
        }
        if(args.size()==2&&args[0]=="--native-gestures-audio-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();auto t=std::make_shared<Track>();t->pcm=booth->tempRoot.getChildFile("gestures-live.f32");t->frames=24000*30;t->sampleRate=24000;t->channels=2;t->duration=30;t->grid={120,0,{},false};t->bpm=120;t->bands.resize(30*150*3,40);
            {FileOutputStream pcm(t->pcm);for(int c=0;c<2;++c)for(int i=0;i<t->frames;++i)pcm.writeFloat(static_cast<float>(.04*std::sin(i*2*MathConstants<double>::pi*(c?660:440)/24000)));}booth->decks[0].show(t);booth->channels[0].fader.setValue(1,dontSendNotification);booth->mt[0].setToggleState(false,dontSendNotification);booth->startMutedCheck();const auto started=Time::getMillisecondCounterHiRes();
            struct Checks{int stage=-2;double at=0;juce::int64 frame=0,host=0;double pos=0;bool sampled=false;Array<var> rows;};auto checks=std::make_shared<Checks>();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,checks]{const auto now=Time::getMillisecondCounterHiRes();auto& d=booth->decks[0];
                if(checks->stage==-2&&booth->audioReady&&d.engineReady){d.transport(3,true,true);booth->startRecording(out.withFileExtension("wav"));checks->stage=-1;}
                else if(checks->stage==-1&&booth->recording){checks->stage=0;checks->at=now;checks->frame=booth->engine.recorder.framesAccepted();}
                if(checks->stage==5||checks->stage==8)d.wave.dragTo(static_cast<float>(100+(now-checks->at)/1000*d.wave.getWidth()/8));
                if(checks->stage>=0&&checks->stage<10&&now-checks->at>300&&!checks->sampled){const auto p=booth->engine.snapshot().decks[0];checks->pos=p.pos;checks->host=p.hostNs;checks->sampled=true;}
                if(checks->stage>=0&&checks->stage<10&&now-checks->at>1100){const auto state=booth->engine.snapshot();const auto p=state.decks[0];const auto end=booth->engine.recorder.framesAccepted();const char* names[]{"normal","nudge-plus","nudge-minus","release","scratch-hold","scratch-reverse","scratch-resume","master-tempo-nudge","paused-scratch","paused-release"};
                    checks->rows.add(syzygy::object({{"case",names[checks->stage]},{"start",checks->frame},{"end",end},{"nativeStartPos",checks->pos},{"nativeEndPos",p.pos},{"nativeStartNs",checks->host},{"nativeEndNs",p.hostNs},{"timelineRate",p.hostNs>checks->host?(p.pos-checks->pos)/((p.hostNs-checks->host)*1e-9):0},{"transportCommands",static_cast<juce::int64>(booth->transportCommands)}}));
                    ++checks->stage;checks->frame=end;checks->at=now;checks->sampled=false;
                    if(checks->stage==1)d.nudge(1,true);if(checks->stage==2)d.nudge(-1,true);if(checks->stage==3)d.nudge(-1,false);
                    if(checks->stage==4)d.wave.beginAt(100);if(checks->stage==5){d.wave.endGesture();d.wave.beginAt(100);}if(checks->stage==6)d.wave.endGesture();
                    if(checks->stage==7){booth->mt[0].setToggleState(true,dontSendNotification);booth->mt[0].onClick();d.nudge(1,true);}
                    if(checks->stage==8){d.jog.end(now,true);d.transport(booth->position(0),false,true);d.wave.beginAt(100);}if(checks->stage==9)d.wave.endGesture();if(checks->stage==10)booth->finishRecording();}
                if(checks->stage==10&&!booth->recordFinalizing){const auto state=booth->engine.snapshot();const auto recording=booth->lastRecordingReport;booth->stopAudio();testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status",recording["status"].toString()=="PASS"&&state.mainsPeak<1e-8?"CAPTURED":"FAIL"},{"simulation",false},{"audioDeviceOpened",true},{"audiblePlayback",false},{"outputGates","hold=0, mainOut=0"},{"mainsPeak",state.mainsPeak},{"recording",recording},{"rows",checks->rows},{"nativeDiagnostic",state.positionDiagnostic}}));quit();return;}
                if(now-started>25000){d.wave.endGesture();booth->finishRecording();booth->stopAudio();testTimer->stopTimer();setApplicationReturnValue(1);quit();}};testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--native-jog-probe"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();auto t=std::make_shared<Track>();t->pcm=booth->tempRoot.getChildFile("jog-probe.f32");t->frames=24000*20;t->sampleRate=24000;t->channels=2;t->duration=20;t->grid={120,0,{},false};t->bpm=120;
            {FileOutputStream pcm(t->pcm);for(int c=0;c<2;++c)for(int i=0;i<t->frames;++i)pcm.writeFloat(static_cast<float>(.04*std::sin(i*2*MathConstants<double>::pi*(c?660:440)/24000)));}booth->decks[0].show(t);booth->channels[0].fader.setValue(1,dontSendNotification);booth->mt[0].setToggleState(false,dontSendNotification);booth->startMutedCheck();const auto started=Time::getMillisecondCounterHiRes();
            struct Checks{int stage=-1;double at=0;Array<var> rows;syzygy::JogController jog;};auto checks=std::make_shared<Checks>();checks->jog.command=[booth](bool active,bool scratch,double hand,bool deadStop){booth->engine.send(syzygy::object({{"t","jog"},{"deck",0},{"active",active},{"scratch",scratch},{"hand",hand},{"deadStop",deadStop}}));};testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,checks]{const auto now=Time::getMillisecondCounterHiRes();checks->jog.tick(now);if(checks->stage==5)checks->jog.input(-1,true,now,true);
                if(checks->stage==-1&&booth->audioReady&&booth->decks[0].engineReady){booth->decks[0].transport(3,true,true);checks->stage=0;checks->at=now;}
                else if(checks->stage>=0&&now-checks->at>700){const auto state=booth->engine.snapshot();checks->rows.add(syzygy::object({{"stage",checks->stage},{"position",state.positionDiagnostic}}));checks->at=now;++checks->stage;
                    if(checks->stage==1)checks->jog.nudge(1,now);if(checks->stage==2)checks->jog.nudge(-1,now);if(checks->stage==3)checks->jog.end(now,true);if(checks->stage==4)checks->jog.input(0,true,now,true);if(checks->stage==5)checks->jog.input(-1,true,now,true);if(checks->stage==6)checks->jog.end(now,true);
                    if(checks->stage==7){booth->mt[0].setToggleState(true,dontSendNotification);booth->mt[0].onClick();checks->jog.nudge(1,now);}if(checks->stage==8){checks->jog.end(now,true);booth->stopAudio();testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status","CAPTURED"},{"simulation",false},{"audiblePlayback",false},{"outputGates","hold=0, mainOut=0"},{"mainsPeak",state.mainsPeak},{"rows",checks->rows}}));quit();return;}}
                if(now-started>16000){checks->jog.end(now,true);booth->stopAudio();testTimer->stopTimer();setApplicationReturnValue(1);quit();}};testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--native-recording-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();
            for(size_t d=0;d<2;++d){auto t=std::make_shared<Track>();t->pcm=booth->tempRoot.getChildFile("record-tone-"+String(static_cast<int>(d))+".f32");t->frames=24000*18;t->sampleRate=24000;t->channels=2;t->duration=18;t->grid={120,0,{},false};t->bpm=120;
                {FileOutputStream pcm(t->pcm);for(int c=0;c<2;++c)for(int i=0;i<t->frames;++i)pcm.writeFloat(static_cast<float>(.04*std::sin(i*2*MathConstants<double>::pi*(d?880:c?660:440)/24000)));}booth->decks[d].show(t);booth->channels[d].fader.setValue(d?0:1,dontSendNotification);booth->mt[d].setToggleState(false,dontSendNotification);}
            booth->startMutedCheck();const auto started=Time::getMillisecondCounterHiRes();struct Checks{int stage=-1;double at=0;juce::int64 frame=0;Array<var> rows;};auto checks=std::make_shared<Checks>();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,checks]{const auto now=Time::getMillisecondCounterHiRes();
                if(checks->stage==-1&&booth->audioReady&&booth->decks[0].engineReady&&booth->decks[1].engineReady){booth->decks[0].play.onClick();booth->decks[1].play.onClick();booth->master.setValue(0,sendNotificationSync);
                    for(const auto& [node,value]:std::initializer_list<std::pair<String,double>>{{"cue1",1},{"phones",1},{"phonesCueBlend",1},{"phonesMasterBlend",0},{"cueMonLevel",0}})booth->engine.send(syzygy::mixerParam(node,"gain",value));
                    booth->startRecording(out.withFileExtension("wav"));checks->stage=0;}
                else if(checks->stage==0&&booth->recording){checks->stage=1;checks->at=now;checks->frame=booth->engine.recorder.framesAccepted();}
                else if(checks->stage>=1&&checks->stage<=4&&now-checks->at>1100){const auto frame=booth->engine.recorder.framesAccepted();const char* names[]{"programme-master-zero-cue-only-B","fader-closed","programme-master-one","echo"};checks->rows.add(syzygy::object({{"case",names[checks->stage-1]},{"start",checks->frame},{"end",frame}}));checks->frame=frame;checks->at=now;
                    if(checks->stage==1)booth->channels[0].fader.setValue(0,sendNotificationSync);
                    if(checks->stage==2){booth->channels[0].fader.setValue(1,sendNotificationSync);booth->master.setValue(1,sendNotificationSync);}
                    if(checks->stage==3){booth->fx.effect.setSelectedId(2,dontSendNotification);booth->fx.depth.setValue(.65,dontSendNotification);booth->fx.beats.setSelectedId(4,dontSendNotification);booth->fx.on.setToggleState(true,dontSendNotification);booth->applyFx();}
                    if(checks->stage==4)booth->finishRecording();++checks->stage;}
                else if(checks->stage==5&&!booth->recordFinalizing&&!booth->recording){const auto state=booth->engine.snapshot();const auto recording=booth->lastRecordingReport;booth->stopAudio();testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status",recording["status"].toString()=="PASS"&&state.mainsPeak<1e-8?"CAPTURED":"FAIL"},{"simulation",false},{"audioDeviceOpened",true},{"audiblePlayback",false},{"outputGates","hold=0, mainOut=0"},{"device",state.device},{"mainsPeak",state.mainsPeak},{"recording",recording},{"phases",checks->rows},{"scope","Real programme recording; internal CUE gate exercised, physical headphone output untested"}}));quit();return;}
                if(now-started>20000){booth->finishRecording();booth->stopAudio();testTimer->stopTimer();setApplicationReturnValue(1);quit();}};testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--upload-pressure-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();
            std::array<File,4> pcm;for(size_t d=0;d<4;++d){pcm[d]=out.getSiblingFile("pressure-"+String(static_cast<int>(d))+".f32");FileOutputStream stream(pcm[d]);if(!stream.openedOk()){setApplicationReturnValue(1);quit();return;}for(int i=0;i<65536*2;++i)stream.writeFloat(static_cast<float>(d+1)*.125f);}
            struct Checks{int stage=0;uint64_t reports=0;std::atomic<int> retired{0},cancelled{0},obsolete{0},unexpected{0};std::array<std::atomic<int>,4> winners{};bool saturated=false,pressureRetired=false;};auto checks=std::make_shared<Checks>();
            struct Owner{std::shared_ptr<Checks> checks;explicit Owner(std::shared_ptr<Checks> c):checks(std::move(c)){}~Owner(){++checks->retired;}};
            booth->engine.captureProtocolTrace(true);booth->startSimulation(out.getSiblingFile("pressure.ipc.json"));const auto started=Time::getMillisecondCounterHiRes();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,pcm,started,checks]{
                if(checks->stage==0&&booth->audioReady){checks->reports=booth->engine.snapshot().positionReports;booth->engine.send(syzygy::object({{"t","test-stall-input"}}));checks->stage=1;}
                else if(checks->stage==1&&booth->engine.snapshot().positionReports>checks->reports){
                    booth->engine.command(syzygy::object({{"t","transport"},{"deck",0},{"pos",8.0},{"rate",1},{"playing",false},{"testPadding",String::repeatedString("x",1048576)}}));checks->stage=6;
                }
                else if(checks->stage==6&&[booth]{for(const auto& row:booth->engine.protocolTrace())if(row["direction"].toString()=="sent"&&row["message"]["t"].toString()=="transport"&&static_cast<double>(row["message"]["pos"])==8.0)return true;return false;}()){
                    // Child acknowledged it is no longer reading. At most one
                    // padded control occupies the pipe as the queue hits 256.
                    for(int i=0;i<300;++i)booth->engine.load(i%4,pcm[static_cast<size_t>(i%4)],65536,48000,2,std::make_shared<Owner>(checks),[checks](bool ok){if(ok)++checks->unexpected;else ++checks->cancelled;});
                    checks->saturated=booth->engine.snapshot().error=="Engine control queue is full";booth->stopAudio();checks->pressureRetired=checks->retired==300&&checks->cancelled==300;
                    booth->startSimulation(out.getSiblingFile("replacement.ipc.json"));checks->stage=2;
                }
                else if(checks->stage==2&&booth->audioReady){checks->reports=booth->engine.snapshot().positionReports;booth->engine.send(syzygy::object({{"t","test-stall-input"},{"resumeMs",400}}));checks->stage=3;}
                else if(checks->stage==3&&booth->engine.snapshot().positionReports>checks->reports){
                    // Same-size source changes, unload, then the final four
                    // banks. Epoch checks must retire every superseded load.
                    for(int i=0;i<96;++i)booth->engine.load(i%4,pcm[static_cast<size_t>((i+1)%4)],65536,48000,2,std::make_shared<Owner>(checks),[checks](bool ok){if(ok)++checks->unexpected;else ++checks->obsolete;});
                    for(int i=0;i<4;++i){booth->engine.unload(i);booth->engine.load(i,pcm[static_cast<size_t>(i)],65536,48000,2,std::make_shared<Owner>(checks),[checks,i](bool ok){if(ok)++checks->winners[static_cast<size_t>(i)];else ++checks->unexpected;});}checks->stage=4;
                }
                else if(checks->stage==4&&std::all_of(checks->winners.begin(),checks->winners.end(),[](const auto& n){return n.load()==1;})){
                    booth->engine.command(syzygy::object({{"t","transport"},{"deck",3},{"pos",9.0},{"rate",1},{"playing",false}}));checks->stage=5;
                }
                else if(checks->stage==5&&booth->engine.snapshot().decks[3].pos==9.0){
                    std::array<int,4> expected;for(size_t i=0;i<4;++i)expected[i]=booth->engine.expectedTrackId(i);booth->stopAudio();const auto ipc=syzygy::readJson(out.getSiblingFile("replacement.ipc.json"));
                    bool payloads=true,loaded=true;Array<var> winners;for(size_t d=0;d<4;++d){winners.add(checks->winners[d].load());int offset=0;bool allocation=false;for(const auto& m:*ipc["messages"].getArray())if(m["t"].toString()=="alloc"&&static_cast<int>(m["deck"])==static_cast<int>(d))allocation=static_cast<int>(m["id"])==expected[d];
                        for(const auto& p:*ipc["patches"].getArray())if(static_cast<int>(p["deck"])==static_cast<int>(d)&&static_cast<int>(p["tid"])==expected[d]){payloads&=static_cast<int>(p["off"])==offset&&static_cast<double>(p["left1"])==(d+1)*.125&&static_cast<double>(p["right1"])==(d+1)*.125;offset+=static_cast<int>(p["frames"]);}loaded&=allocation&&offset==65536;}
                    const bool pass=checks->saturated&&checks->pressureRetired&&checks->obsolete==96&&checks->retired==400&&checks->unexpected==0&&loaded&&payloads;testTimer->stopTimer();
                    syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"saturationDetected",checks->saturated},{"pressureCallbacksAndOwnersRetired",checks->pressureRetired},{"cancelledLoads",checks->cancelled.load()},{"supersededLoads",checks->obsolete.load()},{"winnerCallbacks",winners},{"ownersRetired",checks->retired.load()},{"unexpectedCallbacks",checks->unexpected.load()},{"finalFourDeckPayloads",payloads&&loaded},{"retryTransportObserved",true}}));if(!pass)setApplicationReturnValue(1);quit();return;
                }
                if(Time::getMillisecondCounterHiRes()-started>15000){booth->stopAudio();testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status","FAIL"},{"stage",checks->stage},{"error","upload pressure timed out"},{"audioDeviceOpened",false}}));setApplicationReturnValue(1);quit();}
            };testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--upload-lifecycle-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();
            const auto pcm=out.getSiblingFile("owned-upload.f32");{FileOutputStream stream(pcm);if(!stream.openedOk()||!stream.writeRepeatedByte(0,262144*4)){setApplicationReturnValue(1);quit();return;}}
            struct Checks{int stage=0;uint64_t reports=0;std::atomic<int> inactive{0},unexpected{0},retired{0};std::array<std::atomic<int>,4> failed{},success{};bool allCancelled=false;};auto checks=std::make_shared<Checks>();
            struct Owner{std::shared_ptr<Checks> checks;explicit Owner(std::shared_ptr<Checks> c):checks(std::move(c)){}~Owner(){++checks->retired;}};
            booth->engine.load(0,pcm,262144,48000,1,std::make_shared<Owner>(checks),[checks](bool ok){++checks->inactive;if(ok)++checks->unexpected;});
            booth->engine.captureProtocolTrace(true);booth->startSimulation(out.withFileExtension("ipc.json"));const auto started=Time::getMillisecondCounterHiRes();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,pcm,started,checks]{const auto now=Time::getMillisecondCounterHiRes();
                if(checks->stage==0&&booth->audioReady){checks->reports=booth->engine.snapshot().positionReports;booth->engine.send(syzygy::object({{"t","test-stall-input"}}));checks->stage=1;}
                else if(checks->stage==1&&booth->engine.snapshot().positionReports>checks->reports){
                    for(int i=0;i<4;++i)booth->engine.load(i,pcm,262144,48000,1,std::make_shared<Owner>(checks),[checks,i](bool ok){if(ok)++checks->unexpected;else ++checks->failed[static_cast<size_t>(i)];});
                    booth->engine.command(syzygy::object({{"t","transport"},{"deck",0},{"pos",7.0},{"rate",1},{"playing",false}}));booth->stopAudio();
                    checks->allCancelled=std::all_of(checks->failed.begin(),checks->failed.end(),[](const auto& n){return n.load()==1;});
                    booth->startSimulation(out.getSiblingFile("retry.ipc.json"));checks->stage=2;
                }
                else if(checks->stage==2&&booth->audioReady){
                    for(int i=0;i<4;++i)booth->engine.load(i,pcm,262144,48000,1,std::make_shared<Owner>(checks),[checks,i](bool ok){if(ok)++checks->success[static_cast<size_t>(i)];else ++checks->unexpected;});checks->stage=3;
                }
                else if(checks->stage==3&&std::all_of(checks->success.begin(),checks->success.end(),[](const auto& n){return n.load()==1;})){
                    booth->engine.command(syzygy::object({{"t","transport"},{"deck",0},{"pos",3.0},{"rate",1},{"playing",false}}));checks->stage=4;
                }
                else if(checks->stage==4&&booth->engine.snapshot().decks[0].pos==3.0){
                    booth->stopAudio();const auto trace=booth->engine.protocolTrace();int64 newestEpoch=0;for(const auto& row:trace)newestEpoch=jmax(newestEpoch,static_cast<int64>(row["epoch"]));bool stale=false;for(const auto& row:trace)if(static_cast<int64>(row["epoch"])==newestEpoch&&row["direction"].toString()=="sent"&&row["message"]["t"].toString()=="transport"&&static_cast<double>(row["message"]["pos"])==7.0)stale=true;
                    Array<var> failed,success;for(size_t i=0;i<4;++i){failed.add(checks->failed[i].load());success.add(checks->success[i].load());}
                    const bool pass=checks->inactive==1&&checks->allCancelled&&checks->unexpected==0&&checks->retired==9&&!stale;testTimer->stopTimer();
                    syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"inactiveLoadCompleted",checks->inactive.load()},{"cancelledCallbacks",failed},{"retryCallbacks",success},{"ownersRetired",checks->retired.load()},{"unexpectedCallbacks",checks->unexpected.load()},{"staleTransportReplayed",stale},{"retryTransportObserved",true},{"protocol",trace}}));if(!pass)setApplicationReturnValue(1);quit();return;
                }
                if(now-started>14000){booth->stopAudio();testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status","FAIL"},{"stage",checks->stage},{"error","upload lifecycle timed out"},{"audioDeviceOpened",false}}));setApplicationReturnValue(1);quit();}
            };testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--recording-stop-boundary-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();
            struct Checks{int stage=0;std::atomic_bool release{false},entered{false};int64 before=0;};auto checks=std::make_shared<Checks>();
            booth->engine.observeTap(true);booth->startSimulation(out.withFileExtension("ipc.json"));const auto started=Time::getMillisecondCounterHiRes();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,checks]{const auto now=Time::getMillisecondCounterHiRes();
                if(checks->stage==0&&booth->audioReady){booth->startRecording(out.getSiblingFile("stopped-prefix.wav"));checks->stage=1;}
                else if(checks->stage==1&&booth->recording){checks->before=booth->engine.snapshot().programmeFrames;booth->engine.send(syzygy::object({{"t","test-chunked-tap"}}));checks->stage=2;}
                else if(checks->stage==2&&booth->engine.recorder.framesAccepted()==1000&&booth->engine.snapshot().programmeFrames>=checks->before+1000){
                    booth->recordingJobs.addJob(new Job([checks,closing=booth->closing]{checks->entered=true;while(!checks->release.load()&&!closing->load())Thread::sleep(1);}),true);checks->stage=3;
                }
                else if(checks->stage==3&&checks->entered){
                    booth->finishRecording();checks->before=booth->engine.snapshot().programmeFrames;booth->engine.send(syzygy::object({{"t","test-chunked-tap"}}));checks->stage=4;
                }
                else if(checks->stage==4&&booth->engine.snapshot().programmeFrames>=checks->before+1000){booth->engine.send(syzygy::object({{"t","test-truncated-tap"}}));checks->stage=5;}
                else if(checks->stage==5&&!booth->audioReady&&booth->recordFinalizing){checks->release=true;checks->stage=6;}
                else if(checks->stage==6&&!booth->recordFinalizing&&!booth->lastRecordingReport.isVoid()){
                    const auto result=booth->lastRecordingReport;WavAudioFormat format;std::unique_ptr<AudioFormatReader> reader(format.createReaderFor(new FileInputStream(out.getSiblingFile("stopped-prefix.wav")),true));
                    bool prefix=reader&&reader->lengthInSamples==1000;AudioBuffer<float> data(2,1000);if(prefix)prefix=reader->read(&data,0,1000,0,true,true);
                    if(prefix)for(int i=0;i<1000;++i)prefix&=std::abs(data.getSample(0,i)-.1f*static_cast<float>(i)/1000)<1e-7f&&std::abs(data.getSample(1,i)+.2f*static_cast<float>(i)/1000)<1e-7f;
                    const bool complete=result["status"].toString()=="PASS"&&result["sourceInterrupted"]==var(false)&&static_cast<int64>(result["acceptedFrames"])==1000&&static_cast<int64>(result["writtenFrames"])==1000;
                    const bool pass=prefix&&complete;testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"exactRequestedStereoPrefix",prefix},{"laterProgrammeAndFailureExcluded",complete},{"programmeAfterStopObserved",true},{"recording",result}}));if(!pass)setApplicationReturnValue(1);quit();return;
                }
                if(now-started>14000){checks->release=true;booth->stopAudio();testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status","FAIL"},{"stage",checks->stage},{"error","recording stop boundary timed out"},{"audioDeviceOpened",false}}));setApplicationReturnValue(1);quit();}
            };testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--recording-opening-failure-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();
            struct Checks{
                int stage=0;
                std::atomic_bool release{false},entered{false};
                bool restartedProgrammeObserved=false;
                bool cancelButtonWorked=false;
                bool cancelledWithoutStopping=false;
                var failed,cancelled;
            };
            auto checks=std::make_shared<Checks>();
            const auto gate=[booth,checks]{checks->release=false;checks->entered=false;booth->recordingJobs.addJob(new Job([checks,closing=booth->closing]{checks->entered=true;while(!checks->release.load()&&!closing->load())Thread::sleep(1);}),true);};
            booth->startSimulation(out.withFileExtension("ipc.json"));const auto started=Time::getMillisecondCounterHiRes();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,checks,gate]{const auto now=Time::getMillisecondCounterHiRes();
                if(checks->stage==0&&booth->audioReady){gate();booth->startRecording(out.getSiblingFile("failed-opening.wav"));checks->stage=1;}
                else if(checks->stage==1&&booth->recordOpening&&checks->entered){booth->engine.send(syzygy::object({{"t","test-truncated-tap"}}));checks->stage=2;}
                else if(checks->stage==2&&!booth->audioReady&&booth->recordOpening){checks->release=true;checks->stage=3;}
                else if(checks->stage==3&&!booth->recordOpening&&!booth->recording&&!booth->recordFinalizing&&!booth->lastRecordingReport.isVoid()){
                    checks->failed=booth->lastRecordingReport.clone();booth->startSimulation(out.getSiblingFile("cancel.ipc.json"));checks->stage=4;
                }
                else if(checks->stage==4&&booth->audioReady){gate();booth->startRecording(out.getSiblingFile("cancelled-opening.wav"));checks->stage=5;}
                else if(checks->stage==5&&checks->entered&&booth->recordOpening){
                    booth->stopAudio();
                    booth->engine.observeTap(true);
                    booth->startSimulation(out.getSiblingFile("cancel-restart.ipc.json"));
                    checks->release=true;
                    const auto deadline=Time::getMillisecondCounterHiRes()+3000;
                    // Withhold the GUI's opening completion until the restarted
                    // source has sent a full block to the prepared recorder.
                    while((booth->recordingJobs.getNumJobs()!=0||booth->engine.snapshot().programmeFrames<3)
                        &&Time::getMillisecondCounterHiRes()<deadline)Thread::sleep(1);
                    if(booth->recordingJobs.getNumJobs()==0&&booth->engine.snapshot().programmeFrames>=3){
                        const auto before=booth->engine.snapshot().programmeFrames;
                        booth->engine.send(syzygy::object({{"t","test-chunked-tap"}}));
                        while(booth->engine.snapshot().programmeFrames-before<1000&&Time::getMillisecondCounterHiRes()<deadline)Thread::sleep(1);
                        checks->restartedProgrammeObserved=booth->engine.snapshot().programmeFrames-before>=1000&&booth->recordOpening;
                    }
                    booth->engine.observeTap(false);
                    checks->stage=6;
                }
                else if(checks->stage==6&&!booth->recordOpening&&!booth->recording&&!booth->recordFinalizing&&!booth->lastRecordingReport.isVoid()){
                    checks->cancelled=booth->lastRecordingReport.clone();checks->stage=7;
                }
                else if(checks->stage==7&&booth->audioReady){
                    booth->showRecording();
                    gate();
                    booth->startRecording(out.getSiblingFile("cancelled-from-button.wav"));
                    checks->stage=8;
                }
                else if(checks->stage==8&&checks->entered&&booth->recordOpening){
                    auto& button=booth->recordButton;
                    const bool usable=button.isEnabled()&&button.getButtonText()=="CANCEL REC";
                    if(button.isEnabled())button.onClick();
                    checks->cancelButtonWorked=usable&&booth->recordStopRequested&&!button.isEnabled();
                    checks->release=true;
                    checks->stage=9;
                }
                else if(checks->stage==9&&!booth->recordOpening){
                    if(booth->recording){booth->finishRecording();return;}
                    if(booth->recordFinalizing)return;
                    const auto& report=booth->lastRecordingReport;
                    checks->cancelledWithoutStopping=booth->audioReady&&booth->engine.running()
                        &&booth->recordingWindow->panel->status.getText()=="Recording cancelled"
                        &&report["status"]==var("PASS")&&static_cast<int64>(report["acceptedFrames"])==0
                        &&static_cast<int64>(report["writtenFrames"])==0;
                    booth->startRecording(out.getSiblingFile("healthy.wav"));
                    checks->stage=10;
                }
                else if(checks->stage==10&&booth->recording){booth->engine.send(syzygy::object({{"t","test-chunked-tap"}}));checks->stage=11;}
                else if(checks->stage==11&&booth->engine.recorder.framesAccepted()==1000){booth->stopAudio();checks->stage=12;}
                else if(checks->stage==12&&!booth->recordFinalizing&&!booth->recording){
                    const auto healthy=booth->lastRecordingReport;const bool failed=checks->failed["status"].toString()=="FAIL"&&checks->failed["sourceInterrupted"]==var(true);
                    const bool cancelled=checks->cancelled["status"].toString()=="PASS"&&checks->cancelled["sourceInterrupted"]==var(false)
                        &&static_cast<int64>(checks->cancelled["acceptedFrames"])==0&&static_cast<int64>(checks->cancelled["writtenFrames"])==0;
                    const bool resumed=healthy["status"].toString()=="PASS"&&static_cast<int64>(healthy["writtenFrames"])==1000;
                    const bool pass=failed&&cancelled&&resumed&&checks->restartedProgrammeObserved
                        &&checks->cancelButtonWorked&&checks->cancelledWithoutStopping;
                    testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"pendingOpenFailureRetained",failed},{"intentionalPendingCancellationUnpoisoned",cancelled},{"restartedProgrammeObservedBeforeOpenCompletion",checks->restartedProgrammeObserved},{"nextTakeHealthy",resumed},{"cancelButtonWorked",checks->cancelButtonWorked},{"cancelledWithoutStopping",checks->cancelledWithoutStopping},{"failedOpening",checks->failed},{"cancelledOpening",checks->cancelled},{"healthy",healthy}}));if(!pass)setApplicationReturnValue(1);quit();return;
                }
                if(now-started>14000){checks->release=true;booth->stopAudio();testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status","FAIL"},{"stage",checks->stage},{"error","pending recording acceptance timed out"},{"audioDeviceOpened",false}}));setApplicationReturnValue(1);quit();}
            };testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--recording-source-failure-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();
            booth->startSimulation(out.withFileExtension("ipc.json"));const auto started=Time::getMillisecondCounterHiRes();
            struct Checks{int stage=0;double at=0;var interrupted,retry;bool audioStopped=false,partialAudio=false,recovered=false;};auto checks=std::make_shared<Checks>();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,checks]{const auto now=Time::getMillisecondCounterHiRes();
                if(checks->stage==0&&booth->audioReady){booth->startRecording(out.getSiblingFile("interrupted.wav"));checks->stage=1;}
                else if(checks->stage==1&&booth->recording){booth->engine.send(syzygy::object({{"t","test-truncated-tap"}}));checks->stage=2;}
                else if(checks->stage==2&&!booth->audioReady&&!booth->recording&&!booth->recordFinalizing&&!booth->lastRecordingReport.isVoid()){
                    checks->interrupted=booth->lastRecordingReport.clone();checks->audioStopped=!booth->engine.running();
                    WavAudioFormat format;std::unique_ptr<AudioFormatReader> reader(format.createReaderFor(new FileInputStream(out.getSiblingFile("interrupted.wav")),true));
                    AudioBuffer<float> data(2,4);checks->partialAudio=reader&&reader->lengthInSamples==4&&reader->read(&data,0,4,0,true,true);
                    if(checks->partialAudio)for(int i=0;i<4;++i)checks->partialAudio&=data.getSample(0,i)==.125f&&data.getSample(1,i)==-.25f;
                    booth->startSimulation(out.getSiblingFile("retry.ipc.json"));checks->stage=3;
                }
                else if(checks->stage==3&&booth->audioReady){booth->startRecording(out.getSiblingFile("retry.wav"));checks->stage=4;}
                else if(checks->stage==4&&booth->recording){booth->engine.send(syzygy::object({{"t","test-chunked-tap"}}));checks->at=now;checks->stage=5;}
                else if(checks->stage==5&&now-checks->at>650){booth->stopAudio();checks->stage=6;}
                else if(checks->stage==6&&!booth->recordFinalizing&&!booth->recording){
                    checks->retry=booth->lastRecordingReport.clone();checks->recovered=checks->retry["status"].toString()=="PASS"&&static_cast<int64>(checks->retry["writtenFrames"])==1000&&!booth->engine.running()&&!booth->audioReady;
                    booth->startSimulation(out.getSiblingFile("direct-stop.ipc.json"));checks->stage=7;
                }
                else if(checks->stage==7&&booth->audioReady){booth->engine.recorder.start(out.getSiblingFile("direct-stop.wav"),48000);booth->engine.send(syzygy::object({{"t","test-chunked-tap"}}));checks->stage=8;}
                else if(checks->stage==8&&booth->engine.recorder.framesAccepted()==1000){
                    // Direct adapter shutdown must not turn a requested quit
                    // into source failure while the recorder is still active.
                    booth->engine.stop();booth->engine.recorder.stop();const auto direct=booth->engine.recorder.report();booth->stopAudio();
                    const bool requestedStop=direct["status"].toString()=="PASS"&&static_cast<int64>(direct["writtenFrames"])==1000;
                    const bool incomplete=checks->interrupted["status"].toString()=="FAIL"&&checks->interrupted["sourceInterrupted"]==var(true);
                    const bool pass=incomplete&&checks->audioStopped&&checks->partialAudio&&checks->recovered&&requestedStop;testTimer->stopTimer();
                    syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"sourceFailureReported",incomplete},{"partialStereoAudioPreserved",checks->partialAudio},{"audioStoppedAfterFailure",checks->audioStopped},{"retryAndIntentionalStopPass",checks->recovered},{"directEngineStopPreservesRecording",requestedStop},{"interrupted",checks->interrupted},{"retry",checks->retry},{"directStop",direct}}));if(!pass)setApplicationReturnValue(1);quit();return;
                }
                if(now-started>12000){booth->stopAudio();testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status","FAIL"},{"stage",checks->stage},{"error","source-failure acceptance timed out"},{"simulation",true},{"audioDeviceOpened",false}}));setApplicationReturnValue(1);quit();}
            };testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--recording-lifecycle-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();booth->startSimulation(out.withFileExtension("ipc.json"));const auto started=Time::getMillisecondCounterHiRes();struct Checks{int stage=0;double at=0;bool autoStop=false;};auto checks=std::make_shared<Checks>();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,checks]{const auto now=Time::getMillisecondCounterHiRes();
                if(checks->stage==0&&booth->audioReady){booth->startRecording(out.getSiblingFile("stop-audio.wav"));checks->stage=1;}
                else if(checks->stage==1&&booth->recording){booth->engine.send(syzygy::object({{"t","test-chunked-tap"}}));checks->stage=2;checks->at=now;}
                else if(checks->stage==2&&now-checks->at>650){booth->stopAudio();checks->stage=3;}
                else if(checks->stage==3&&!booth->recordFinalizing){checks->autoStop=!booth->recording&&booth->lastRecordingReport["status"].toString()=="PASS"&&static_cast<juce::int64>(booth->lastRecordingReport["writtenFrames"])==1000;
                    booth->startSimulation(out.getSiblingFile("close.ipc.json"));checks->stage=4;}
                else if(checks->stage==4&&booth->audioReady){booth->startRecording(out.getSiblingFile("close-app.wav"));checks->stage=5;}
                else if(checks->stage==5&&booth->recording){booth->engine.send(syzygy::object({{"t","test-chunked-tap"}}));checks->stage=6;checks->at=now;}
                else if(checks->stage==6&&now-checks->at>650){const bool pass=checks->autoStop&&booth->recording&&booth->engine.recorder.framesAccepted()==1000;testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"stopAudioFinalizesRecording",checks->autoStop},{"closingAppWhileRecording",booth->recording}}));if(!pass)setApplicationReturnValue(1);quit();return;}
                if(now-started>12000){booth->stopAudio();testTimer->stopTimer();setApplicationReturnValue(1);quit();}};testTimer->startTimer(10);return;
        }
        if(args.size()==3&&args[0]=="--recording-recover-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());
            const File out(args[2]);out.getParentDirectory().createDirectory();
            booth->showRecording();
            booth->recoverRecording(File(args[1]));
            testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out]{
                if(booth->recordRecovering)return;
                const auto report=booth->lastRecordingReport;
                const auto outcome=report["status"].toString();
                auto& panel=*booth->recordingWindow->panel;
                syzygy::writeJson(out,syzygy::object({{"result",report},{"panelTitle",panel.status.getText()},{"panelDetail",panel.detail.getText()},
                    {"revealEnabled",panel.reveal.isEnabled()},{"audioDeviceOpened",false}}));
                testTimer->stopTimer();
                if(outcome!="RECOVERED"&&outcome!="UNCHANGED")setApplicationReturnValue(1);
                quit();
            };
            testTimer->startTimer(20);return;
        }
        if(args.size()==2&&args[0]=="--recording-boundary-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();booth->startSimulation(out.withFileExtension("ipc.json"));const auto started=Time::getMillisecondCounterHiRes();auto phase=std::make_shared<int>(0);auto at=std::make_shared<double>(0);testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,phase,at]{const auto now=Time::getMillisecondCounterHiRes();if(*phase==0&&booth->audioReady){booth->engine.send(syzygy::object({{"t","test-chunked-tap"}}));*phase=1;*at=now;}
                else if(*phase==1&&now-*at>60){booth->engine.recorder.start(out.withFileExtension("wav"),48000);*phase=2;}
                else if(*phase==2&&now-*at>650){booth->engine.recorder.stop();const auto report=booth->engine.recorder.report();booth->stopAudio();WavAudioFormat format;std::unique_ptr<AudioFormatReader> reader(format.createReaderFor(new FileInputStream(out.withFileExtension("wav")),true));bool pass=reader&&reader->lengthInSamples==999&&report["status"].toString()=="PASS";
                    if(pass){AudioBuffer<float> samples(2,999);pass=reader->read(&samples,0,999,0,true,true);for(int i=0;i<999;++i)pass&=samples.getSample(0,i)==static_cast<float>(.1*(i+1)/1000)&&samples.getSample(1,i)==static_cast<float>(-.2*(i+1)/1000);}
                    testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"partialFrameStartRecovered",pass},{"recording",report}}));if(!pass)setApplicationReturnValue(1);quit();return;}
                if(now-started>8000){booth->stopAudio();testTimer->stopTimer();setApplicationReturnValue(1);quit();}};testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--midi-picker-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();booth->showMidi();booth->midiPanel->router.bindings.clear();
            booth->applyViewCommand(10);
            const auto midiImage=out.getSiblingFile(out.getFileNameWithoutExtension()+"-panel.png");
            {FileOutputStream png(midiImage);auto& panel=*booth->midiPanel;PNGImageFormat().writeImageToStream(panel.createComponentSnapshot(panel.getLocalBounds()),png);}
            const auto before=booth->channels[0].hi.getValue();const auto commands=booth->transportCommands;booth->midiPanel->pick.onClick();const auto point=booth->getLocalArea(&booth->channels[0].hi,booth->channels[0].hi.getLocalBounds()).getCentre();booth->midiPicker.hoverAt(point);const bool highlighted=booth->midiPicker.hovered>=0;
            {FileOutputStream png(out.withFileExtension("png"));PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);}
            booth->midiPicker.selectAt(point);const bool noAction=booth->channels[0].hi.getValue()==before&&booth->transportCommands==commands;
            booth->midiPanel->enqueue({1,0,22,100});booth->midiPanel->drain();const auto& bindings=booth->midiPanel->router.bindings;const bool bound=bindings.size()==1&&bindings[0].target=="mx@djm-a9:ch0.eqHi"&&bindings[0].mode=="absolute";
            const bool learnSilent=booth->channels[0].hi.getValue()==before;
            const auto sendEq=[&](int value){booth->midiPanel->enqueue({1,0,22,value});booth->midiPanel->drain();};
            sendEq(110);
            const bool learnWaitsForPickup=booth->channels[0].hi.getValue()==before;
            sendEq(32);
            const bool learnCrossingIsSilent=booth->channels[0].hi.getValue()==before;
            sendEq(127);
            const bool acts=booth->channels[0].hi.getValue()==1;
            booth->midiPanel->pick.onClick();booth->midiPicker.keyPressed(KeyPress(KeyPress::escapeKey));const bool cancel=!booth->midiPicker.isVisible();
            booth->fxOpen=true;booth->fx.setVisible(true);booth->resized();
            {FileOutputStream png(out.getSiblingFile(out.getFileNameWithoutExtension()+"-color-panel.png"));PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);}
            const auto colorPoint=booth->getLocalArea(&booth->fx.color.parameter,booth->fx.color.parameter.getLocalBounds()).getCentre();
            const auto colorBefore=booth->fx.color.parameter.getValue();
            booth->midiPanel->pick.onClick();booth->midiPicker.hoverAt(colorPoint);
            const bool colorHighlight=booth->midiPicker.hovered>=0;
            booth->midiPicker.selectAt(colorPoint);
            const auto sendColor=[&](int value){booth->midiPanel->enqueue({1,0,23,value});booth->midiPanel->drain();};
            sendColor(95);
            const bool colorSilent=booth->fx.color.parameter.getValue()==colorBefore;
            sendColor(127);
            const bool colorPickupHeld=booth->fx.color.parameter.getValue()==colorBefore;
            sendColor(40);
            const bool colorCrossingSilent=booth->fx.color.parameter.getValue()==colorBefore;
            sendColor(127);
            const auto selectorPoint=booth->getLocalArea(&booth->fx.color.select[0],booth->fx.color.select[0].getLocalBounds()).getCentre();booth->midiPanel->pick.onClick();booth->midiPicker.selectAt(selectorPoint);booth->midiPanel->enqueue({0,0,24,127});booth->midiPanel->drain();const bool selectSilent=booth->fx.color.selectedType==5;booth->midiPanel->enqueue({0,0,24,0});booth->midiPanel->drain();booth->midiPanel->enqueue({0,0,24,127});booth->midiPanel->drain();
            const bool colorPicker=colorHighlight&&colorSilent&&colorPickupHeld&&colorCrossingSilent
                &&selectSilent&&booth->fx.color.parameter.getValue()==1&&booth->fx.color.selectedType==0&&booth->midiPanel->router.bindings.size()==3;
            auto& deck=booth->decks[0];
            booth->midiPanel->pick.onClick();
            const auto panelPoint=booth->getLocalArea(&deck.deckPanel,deck.deckPanel.getLocalBounds()).getCentre();
            const bool navigation=!booth->midiPicker.hitTest(panelPoint.x,panelPoint.y);
            deck.deckPanel.setSelectedId(2,dontSendNotification);
            deck.deckPanel.onChange();
            const auto loopPoint=booth->getLocalArea(&deck.loopHalf,deck.loopHalf.getLocalBounds()).getCentre();
            booth->midiPicker.hoverAt(loopPoint);
            const int hovered=booth->midiPicker.hovered;
            const bool deckBankPicker=navigation&&booth->midiPicker.isVisible()&&hovered>=0
                &&booth->midiPicker.entries[static_cast<size_t>(hovered)].target=="midi:d0.loop-half"
                &&!deck.hot[0].isShowing();
            auto& level=booth->channels[0].fader;
            booth->midiPicker.hoverAt(booth->getLocalArea(&level,level.getLocalBounds()).getCentre());
            const int levelEntry=booth->midiPicker.hovered;
            const bool levelPicker=level.getSliderStyle()==Slider::RotaryVerticalDrag&&levelEntry>=0
                &&booth->midiPicker.entries[static_cast<size_t>(levelEntry)].target=="mx@djm-a9:ch0.fader";
            prepareMidiLoopDeck(deck);
            const auto pickLoop=[&](Component& control,const String& target){
                const auto centre=booth->getLocalArea(&control,control.getLocalBounds()).getCentre();
                booth->midiPicker.hoverAt(centre);
                const auto entry=booth->midiPicker.hovered;
                if(entry<0||booth->midiPicker.entries[static_cast<size_t>(entry)].target!=target)return false;
                booth->midiPicker.selectAt(centre);
                return !booth->midiPicker.isVisible()&&!deck.wave.loopActive;
            };
            const auto input=[&](int type,int number,int value){booth->midiPanel->enqueue({type,0,number,value});booth->midiPanel->drain();};
            const bool sizeTarget=pickLoop(deck.loopSize,"midi:d0.loop-size");
            input(1,25,1);
            const bool sizeLearnSilent=deck.loopBeats==4&&!deck.wave.loopActive;
            input(1,25,1);
            const bool sizePicker=sizeTarget&&sizeLearnSilent&&deck.loopBeats==8&&!deck.wave.loopActive
                &&bindings.size()==4&&bindings.back().mode=="relative-2c";
            booth->midiPanel->pick.onClick();
            {FileOutputStream png(out.getSiblingFile(out.getFileNameWithoutExtension()+"-loop-panel.png"));PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);}
            const bool autoTarget=pickLoop(deck.autoLoop,"midi:d0.auto-loop");
            input(0,26,127);
            const bool pressLearnSilent=!deck.wave.loopActive;
            input(0,26,0);input(0,26,127);
            const bool caught=deck.wave.loopActive&&deck.autoLoop.getToggleState()
                &&deck.wave.loopStart==3.5&&deck.wave.loopEnd==7.5;
            input(1,25,127);
            const bool resized=deck.wave.loopActive&&deck.wave.loopStart==3.5&&deck.wave.loopEnd==5.5;
            input(0,26,0);input(0,26,127);input(0,26,0);
            const bool exited=!deck.wave.loopActive&&!deck.autoLoop.getToggleState();
            deck.setPosition(9.74);
            input(0,26,127);input(0,26,0);
            const bool autoLoopPicker=autoTarget&&pressLearnSilent&&caught&&resized&&exited
                &&deck.wave.loopActive&&deck.wave.loopStart==9.5&&deck.wave.loopEnd==11.5
                &&bindings.size()==5&&bindings.back().mode=="button";
            booth->fxButton.onClick(); // Start with the FX drawer closed.
            booth->midiPanel->pick.onClick();
            const auto fxPoint=booth->getLocalArea(&booth->fxButton,booth->fxButton.getLocalBounds()).getCentre();
            auto* fxTarget=booth->getComponentAt(fxPoint);
            if(fxTarget==&booth->fxButton)booth->fxButton.onClick();
            booth->midiPicker.hoverAt(booth->getLocalArea(&booth->fx.depth,booth->fx.depth.getLocalBounds()).getCentre());
            const auto depthEntry=booth->midiPicker.hovered;
            const bool fxNavigation=fxTarget==&booth->fxButton&&booth->midiPicker.isVisible()&&booth->fx.isShowing()
                &&depthEntry>=0&&booth->midiPicker.entries[static_cast<size_t>(depthEntry)].target=="mx@djm-a9:fx.depth";
            const auto instructions=booth->midiPicker.instructionBounds;
            const bool clearFooter=!instructions.isEmpty()&&booth->getLocalBounds().contains(instructions)&&instructions.getY()==booth->status.getY()&&
                !instructions.intersects(booth->crossfader.getBounds());
            if(fxNavigation){
                FileOutputStream png(out.getSiblingFile(out.getFileNameWithoutExtension()+"-fx-picker.png"));
                PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);
            }

            deck.deckPanel.setSelectedId(3,dontSendNotification);
            deck.deckPanel.onChange();
            deck.jumpSize.setSelectedId(3,dontSendNotification); // One beat.
            const auto jumpPoint=booth->getLocalArea(&deck.jumpSize,deck.jumpSize.getLocalBounds()).getCentre();
            booth->midiPicker.hoverAt(jumpPoint);
            const auto jumpEntry=booth->midiPicker.hovered;
            const bool jumpTarget=jumpEntry>=0&&booth->midiPicker.entries[static_cast<size_t>(jumpEntry)].target=="midi:d0.jump-size";
            bool jumpPicker=false;
            if(jumpTarget){
                booth->midiPicker.selectAt(jumpPoint);
                const auto previousPosition=deck.currentPosition();
                booth->midiPanel->sensitivity.setValue(.5,dontSendNotification);
                input(1,27,1);
                const bool silent=deck.jumpSize.getSelectedId()==3;
                input(1,27,1);
                const bool fractionalStep=deck.jumpSize.getSelectedId()==3;
                input(1,27,1);
                const bool increased=deck.jumpSize.getSelectedId()==4;
                double resolvedJump=0;
                auto originalJump=std::move(deck.onBeatJump);
                deck.onBeatJump=[&resolvedJump](double beats){resolvedJump=beats;};
                deck.beatJump(1);
                deck.onBeatJump=std::move(originalJump);
                input(1,27,126);
                const bool decreased=deck.jumpSize.getSelectedId()==3;
                input(1,27,63);
                const bool highClamp=deck.jumpSize.getSelectedId()==deck.jumpSize.getNumItems();
                input(1,27,64);
                const bool lowClamp=deck.jumpSize.getSelectedId()==1;
                syzygy::MidiRouter reloaded;
                reloaded.load(booth->midiPanel->router.save());
                const bool mappingReloaded=reloaded.bindings.size()==6&&reloaded.bindings.back().target=="midi:d0.jump-size";
                auto& bankDeck=booth->decks[2];
                bankDeck.jumpSize.setSelectedId(3,dontSendNotification);
                booth->midiPanel->router.layered=true;
                booth->midiPanel->router.switchBank("left");
                input(1,27,2);
                const bool banked=bankDeck.jumpSize.getSelectedId()==4&&deck.jumpSize.getSelectedId()==1;
                jumpPicker=silent&&fractionalStep&&increased&&decreased&&highClamp&&lowClamp&&banked&&mappingReloaded
                    &&resolvedJump==2&&deck.currentPosition()==previousPosition&&bindings.size()==6&&bindings.back().mode=="relative-2c";
            }
            bool compactFxPicker=true;
            Array<var> fxPickerLayouts;
            const auto originalSize=booth->getLocalBounds();
            const bool originalSingle=booth->singleDeck;
            const bool originalLibrary=booth->libraryOpen;
            for(const int width:{640,900,1440})for(const bool library:{false,true}){
                booth->libraryOpen=library;
                booth->setSingleDeck(width<=900);
                booth->setSize(width,680);
                booth->midiPanel->pick.onClick();
                auto& fx=booth->fx;
                struct Target {Component* control;const char* id;const char* label;};
                const std::array<Target,6> targets{{
                    {&fx.time,"mx@djm-a9:fx.time","Beat FX / Time"},
                    {&fx.depth,"mx@djm-a9:fx.depth","Beat FX / Depth"},
                    {&fx.frequency[2],"mx@djm-a9:fx.freqLow","Beat FX / Low band"},
                    {&fx.color.select[1],"mx@djm-a9:scfx.dubecho","Color FX / Dub Echo"},
                    {&fx.color.select[5],"mx@djm-a9:scfx.filter","Color FX / Filter"},
                    {&fx.color.parameter,"mx@djm-a9:scfx.param","Color FX / Parameter"}}};
                bool usable=fx.isShowing()&&booth->midiPicker.isShowing();
                for(const auto& [control,target,label]:targets){
                    const auto bounds=booth->getLocalArea(control,control->getLocalBounds());
                    booth->midiPicker.hoverAt(bounds.getCentre());
                    const auto currentEntry=booth->midiPicker.hovered;
                    usable&=bounds.getWidth()>=24&&bounds.getHeight()>=24&&
                        booth->getLocalArea(&fx,fx.getLocalBounds()).contains(bounds)&&currentEntry>=0&&
                        booth->midiPicker.entries[static_cast<size_t>(currentEntry)].target==target;
                    if(currentEntry>=0){
                        const auto& entry=booth->midiPicker.entries[static_cast<size_t>(currentEntry)];
                        const auto badge=booth->midiPicker.labelBounds(entry);
                        usable&=entry.label==label&&booth->getLocalBounds().contains(badge)&&
                            !bounds.intersects(badge);
                    }
                }
                const auto instruction=booth->midiPicker.instruction();
                usable&=instruction.contains("Esc cancels")&&
                    GlyphArrangement::getStringWidthInt(syzygy::MappingOverlay::captionFont(),instruction)
                        <=booth->midiPicker.instructionBounds.getWidth()-16;
                fxPickerLayouts.add(syzygy::object({{"width",width},{"library",library},{"depthWidth",fx.depth.getWidth()},
                    {"colorParameterWidth",fx.color.parameter.getWidth()},{"pass",usable}}));
                compactFxPicker&=usable;
                if(width==640){
                    const auto shot=out.getSiblingFile(out.getFileNameWithoutExtension()+
                        (library?"-compact-fx-with-library.png":"-compact-fx.png"));
                    FileOutputStream png(shot);
                    PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);
                }
                booth->setSize(width+1,680);
                const bool cleared=booth->midiPicker.hovered<0;
                const bool escaped=booth->keyPressed(KeyPress(KeyPress::escapeKey));
                compactFxPicker&=cleared&&escaped&&!booth->midiPicker.isVisible();
            }
            booth->libraryOpen=originalLibrary;
            booth->setSize(originalSize.getWidth(),originalSize.getHeight());
            booth->setSingleDeck(originalSingle);
            auto& panel=*booth->midiPanel;
            TextButton* monitorButton=nullptr;
            for(auto* child:panel.getChildren())
                if(auto* button=dynamic_cast<TextButton*>(child);button&&button->getButtonText()=="MIDI MONITOR")
                    monitorButton=button;
            bool midiPanelFits=monitorButton!=nullptr;
            Array<var> midiLayouts;
            if(monitorButton)for(const auto size:std::array<Point<int>,3>{{{624,440},{784,560},{900,570}}}){
                panel.setSize(size.x,size.y);
                for(const bool monitor:{false,true}){
                    if(monitor)monitorButton->onClick();
                    const auto& children=panel.getChildren();
                    bool controlsFit=panel.table.isVisible()!=monitor;
                    int reconnectWidth=0;
                    for(int i=0;i<children.size();++i){
                        const auto* child=children[i];
                        if(!child->isVisible())continue;
                        const auto bounds=child->getBounds();
                        controlsFit&=panel.getLocalBounds().contains(bounds)&&bounds.getWidth()>=45&&bounds.getHeight()>=18;
                        if(const auto* toggle=dynamic_cast<const ToggleButton*>(child);toggle&&toggle->getButtonText()=="Reconnect on launch")
                            reconnectWidth=bounds.getWidth();
                        for(int j=i+1;j<children.size();++j)
                            if(children[j]->isVisible())controlsFit&=!bounds.intersects(children[j]->getBounds());
                    }
                    controlsFit&=reconnectWidth>=135;
                    midiPanelFits&=controlsFit;
                    midiLayouts.add(syzygy::object({{"width",size.x},{"height",size.y},{"monitor",monitor},
                        {"reconnectWidth",reconnectWidth},{"pass",controlsFit}}));
                    if(monitor)monitorButton->onClick();
                }
            }
            Array<var> compactCaptures;
            bool compactCapturesPass=monitorButton!=nullptr;
            String compactCaptureError=monitorButton?String():String("MIDI MONITOR view not found");
            bool compactSizeOk=false;
            if(monitorButton){
                panel.setSize(624,440);
                compactSizeOk=panel.getWidth()==624&&panel.getHeight()==440;
                if(!compactSizeOk)compactCaptureError="Compact panel size did not apply";
                if(!panel.table.isVisible())monitorButton->onClick();
                const auto writeSnapshot=[&](const File& file){
                    const auto image=panel.createComponentSnapshot(panel.getLocalBounds());
                    bool written=false;
                    {
                        file.deleteFile();
                        FileOutputStream png(file);
                        written=png.openedOk()&&image.isValid()
                            &&PNGImageFormat().writeImageToStream(image,png);
                        if(written)png.flush();
                    }
                    return written&&file.existsAsFile()&&file.getSize()>0;
                };
                const auto captureCompact=[&](const String& state,int expectedDevices,const String& expectedClosed){
                    const auto base=out.getFileNameWithoutExtension()+"-compact-"+state;
                    const auto panelShot=out.getSiblingFile(base+"-panel.png");
                    const auto monitorShot=out.getSiblingFile(base+"-monitor.png");
                    const bool panelView=panel.table.isVisible();
                    const int panelCount=panel.device.getNumItems();
                    const int panelSelected=panel.device.getSelectedId();
                    const auto panelClosed=panel.device.getTextWhenNothingSelected();
                    const bool panelConnect=panel.connect.isEnabled();
                    const bool panelState=panelCount==expectedDevices&&panelSelected==0
                        &&panelClosed==expectedClosed&&!panelConnect;
                    const bool panelWritten=writeSnapshot(panelShot);
                    monitorButton->onClick();
                    const bool monitorView=!panel.table.isVisible();
                    const int monitorCount=panel.device.getNumItems();
                    const int monitorSelected=panel.device.getSelectedId();
                    const auto monitorClosed=panel.device.getTextWhenNothingSelected();
                    const bool monitorConnect=panel.connect.isEnabled();
                    const bool monitorState=monitorCount==expectedDevices&&monitorSelected==0
                        &&monitorClosed==expectedClosed&&!monitorConnect;
                    const bool monitorWritten=writeSnapshot(monitorShot);
                    monitorButton->onClick();
                    const bool restoredView=panel.table.isVisible();
                    const bool ok=panelView&&monitorView&&restoredView
                        &&panelState&&monitorState&&panelWritten&&monitorWritten;
                    compactCapturesPass&=ok;
                    compactCaptures.add(syzygy::object({{"state",state},{"expectedDeviceCount",expectedDevices},
                        {"expectedClosedText",expectedClosed},
                        {"panelView",panelView},{"monitorView",monitorView},{"restoredView",restoredView},
                        {"panelWritten",panelWritten},{"monitorWritten",monitorWritten},
                        {"panel",syzygy::object({{"deviceCount",panelCount},{"selectedId",panelSelected},
                            {"closedText",panelClosed},{"connectEnabled",panelConnect},{"file",panelShot.getFullPathName()}})},
                        {"monitor",syzygy::object({{"deviceCount",monitorCount},{"selectedId",monitorSelected},
                            {"closedText",monitorClosed},{"connectEnabled",monitorConnect},{"file",monitorShot.getFullPathName()}})},
                        {"pass",ok}}));
                };
                juce::Array<juce::MidiDeviceInfo> noInputs;
                panel.setDeviceChoices(noInputs);
                captureCompact("no-inputs",0,"No MIDI inputs detected");
                juce::Array<juce::MidiDeviceInfo> available;
                available.add({"CDJ-3000","left"});
                available.add({"DJM-A9","mixer"});
                panel.setDeviceChoices(available);
                captureCompact("available",2,"Select MIDI input");
            }
            compactCapturesPass&=compactSizeOk;
            const BorderSize<int> frame(32,8,8,8);
            const juce::Rectangle<int> smallDisplay(-640,40,640,480), largeDisplay(0,0,1440,900);
            const auto narrowWindow=fittedWindowBounds(smallDisplay,frame,{900,570});
            const auto regularWindow=fittedWindowBounds(largeDisplay,frame,{900,570});
            const bool midiWindowFits=smallDisplay.contains(frame.addedTo(narrowWindow))
                &&narrowWindow.getWidth()==624&&narrowWindow.getHeight()==440
                &&largeDisplay.contains(frame.addedTo(regularWindow))
                &&regularWindow.getWidth()==900&&regularWindow.getHeight()==570;
            const bool pass=highlighted&&noAction&&bound&&learnSilent&&learnWaitsForPickup&&learnCrossingIsSilent&&acts&&cancel&&colorPicker
                &&deckBankPicker&&levelPicker&&sizePicker&&autoLoopPicker&&fxNavigation&&jumpPicker&&clearFooter
                &&midiPanelFits&&midiWindowFits&&compactCapturesPass&&compactFxPicker;
            syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},
                {"audioDeviceOpened",false},{"midiDeviceOpened",false},{"hoverHighlight",highlighted},
                {"pickDoesNotChangeControl",noAction},{"mappingLearned",bound},{"learnDoesNotChangeControl",learnSilent},
                {"learnWaitsForPickup",learnWaitsForPickup},{"learnCrossingIsSilent",learnCrossingIsSilent},
                {"mappedControlWorks",acts},{"escapeCancels",cancel},{"soundColorPicker",colorPicker},
                {"soundColorPickupHeld",colorPickupHeld},{"soundColorPickupCrossingSilent",colorCrossingSilent},
                {"deckBankPicker",deckBankPicker},{"channelLevelPicker",levelPicker},{"loopSizePicker",sizePicker},
                {"autoLoopPicker",autoLoopPicker},{"quantizedLoopCatch",caught},{"loopResize",resized},{"loopExit",exited},
                {"fxNavigationDuringPick",fxNavigation},{"beatJumpLengthPicker",jumpPicker},{"pickerInstructionsClearOfControls",clearFooter},
                {"fxPickerLayouts",fxPickerLayouts},{"compactFxPicker",compactFxPicker},
                {"midiPanelLayouts",midiLayouts},{"midiWindowFitsWorkArea",midiWindowFits},
                {"compactCaptures",compactCaptures},{"compactCapturesPass",compactCapturesPass},
                {"compactCaptureError",compactCaptureError},{"compactSizeOk",compactSizeOk},
                {"automaticTestProfile",temporaryTestProfile.getFullPathName()}}));
            if(!pass)setApplicationReturnValue(1);quit();return;
        }
        if(args.size()==2&&args[0]=="--midi-profile-reload-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());
            booth->showMidi();
            auto& panel=*booth->midiPanel;
            const auto savedCount=panel.router.bindings.size();
            const auto beforeEq=booth->channels[0].hi.getValue();
            const auto beforeParam=booth->fx.color.parameter.getValue();
            const auto beforeColor=booth->fx.color.selectedType;
            panel.enqueue({1,0,22,127});
            panel.enqueue({1,0,23,127});
            panel.enqueue({0,0,24,127});
            panel.drain();
            const bool eq=beforeEq!=1&&booth->channels[0].hi.getValue()==1;
            const bool param=beforeParam!=1&&booth->fx.color.parameter.getValue()==1;
            const bool color=beforeColor!=0&&booth->fx.color.selectedType==0;
            auto& deck=booth->decks[0];
            prepareMidiLoopDeck(deck);
            panel.enqueue({1,0,25,1});panel.drain();
            const bool loopSize=deck.loopBeats==8&&!deck.wave.loopActive;
            panel.enqueue({0,0,26,127});panel.drain();
            const bool autoLoop=deck.wave.loopActive&&deck.wave.loopStart==3.5&&deck.wave.loopEnd==7.5;
            deck.jumpSize.setSelectedId(3,dontSendNotification);
            const auto position=deck.currentPosition();
            panel.enqueue({1,0,27,2});panel.drain();
            const bool jumpSize=deck.jumpSize.getSelectedId()==4&&deck.currentPosition()==position;
            const bool passed=savedCount==6&&eq&&param&&color&&loopSize&&autoLoop&&jumpSize;
            syzygy::writeJson(File(args[1]),syzygy::object({{"status",passed?"PASS":"FAIL"},
                {"savedBindings",static_cast<int>(savedCount)},{"mixerEQ",eq},{"soundColorParameter",param},
                {"soundColorSelector",color},{"loopSize",loopSize},{"autoLoop",autoLoop},{"beatJumpLength",jumpSize},
                {"audioDeviceOpened",false},{"midiDeviceOpened",false}}));
            if(!passed)setApplicationReturnValue(1);
            quit();
            return;
        }
        if(args.size()==2&&(args[0]=="--midi-controls-test"||args[0]=="--inpulse-500-test"||args[0]=="--midi-inputs-test"||args[0]=="--club-midi-test")){
            const bool clubMidi=args[0]=="--club-midi-test";
            const bool multiInput=args[0]=="--midi-inputs-test"||clubMidi;
            const bool starter=args[0]=="--inpulse-500-test";
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();
            auto track=std::make_shared<Track>();track->pcm=booth->tempRoot.getChildFile("midi-control.f32");track->frames=24000*16;track->sampleRate=24000;track->channels=2;track->duration=16;track->grid={120,0,{},false};track->bpm=120;
            {FileOutputStream samples(track->pcm);for(int c=0;c<2;++c)for(int i=0;i<track->frames;++i)samples.writeFloat(static_cast<float>(.02*std::sin(i*2*MathConstants<double>::pi*440/24000)));}
            booth->decks[0].show(track);booth->decks[2].show(track);booth->showMidi();
            if(starter||multiInput){
                booth->decks[1].show(track);booth->decks[3].show(track);
                booth->routing.setSelectedId(2,dontSendNotification);
                booth->startSimulation(out.withFileExtension("ipc.json"),4);
                const auto started=Time::getMillisecondCounterHiRes();
                testTimer=std::make_unique<CallbackTimer>();
                testTimer->action=[this,booth,out,started,multiInput,clubMidi]{
                    if(booth->audioReady&&std::all_of(booth->decks.begin(),booth->decks.end(),[](const Deck& d){return d.engineReady;})){
                        const auto result=multiInput?syzygy::MidiInputTests::run(*booth,clubMidi):exerciseInpulse500(*booth);
                        testTimer->stopTimer();booth->stopAudio();syzygy::writeJson(out,result);
                        if(result["status"].toString()!="PASS")setApplicationReturnValue(1);
                        quit();
                    }else if(Time::getMillisecondCounterHiRes()-started>12000){
                        testTimer->stopTimer();booth->stopAudio();setApplicationReturnValue(1);quit();
                    }
                };
                testTimer->startTimer(10);return;
            }
            booth->midiPanel->router.bindings.clear();booth->midiPanel->router.layered=true;
            auto& r=booth->midiPanel->router;const auto bind=[&](const String& target,int type,int number,const String& mode="button"){syzygy::MidiBinding b;b.target=target;b.source={type,0,number,0};b.mode=mode;r.bind(b);};
            bind("d0@cdj-3000x:play",0,60);bind("d0@cdj-3000x:cue",0,61);bind("midi:d0.cue-set",0,64);bind("midi:deck-left",0,62);bind("midi:d0.auto-loop",0,63);bind("midi:d0.loop-size",1,10,"relative-2c");bind("mx@djm-a9:ch0.fader",1,20,"absolute");
            const std::array<String,5> bankedKnobs{"trim","eqHi","eqMid","eqLo","color"};
            for(size_t i=0;i<bankedKnobs.size();++i)
                bind("mx@djm-a9:ch0."+bankedKnobs[i],1,30+static_cast<int>(i),"absolute");
            bind("mx@djm-a9:scfx.param",1,21,"absolute");bind("mx@djm-a9:scfx.noise",0,65);bind("mx@djm-a9:scfx.filter",0,66);
            bind("d0@cdj-3000x:jog/touch",0,69);
            bind("d0@cdj-3000x:loopin",0,70);
            bind("d0@cdj-3000x:loopout",0,71);
            bind("d0@cdj-3000x:jogtop",1,72,"jog-2c");
            booth->startSimulation(out.withFileExtension("ipc.json"));const auto started=Time::getMillisecondCounterHiRes();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started]{if(booth->audioReady&&booth->decks[0].engineReady&&booth->decks[2].engineReady){auto& p=*booth->midiPanel;const auto input=[&](int type,int number,int value){p.enqueue({type,0,number,value});p.drain();};
                input(0,60,127);input(0,60,127);input(0,60,0);const bool play=booth->decks[0].playing;
                input(0,60,127);input(0,60,0);input(0,61,127);const bool cue=booth->decks[0].playing;input(0,61,0);const bool release=!booth->decks[0].playing;
                input(0,61,127);input(0,60,127);input(0,60,0);input(0,61,0);const bool latch=booth->decks[0].playing;
                input(1,20,127);const bool fader=booth->channels[0].fader.getValue()==1;input(1,10,1);input(1,10,1);input(0,63,127);input(0,63,0);const bool loop=booth->decks[0].wave.loopActive&&booth->decks[0].loopBeats==16&&booth->decks[0].wave.loopEnd-booth->decks[0].wave.loopStart>7.9;
                auto& activeLoop=booth->decks[0];
                activeLoop.resizeBeatLoop(1./16);
                const auto loopStart=activeLoop.wave.loopStart;
                input(1,10,127);
                const bool shortLoop=activeLoop.loopBeats==1./32&&activeLoop.wave.loopActive
                    &&activeLoop.wave.loopStart==loopStart&&std::abs(activeLoop.wave.loopEnd-loopStart-1./64)<1e-9;
                input(1,10,127);
                const bool lowerStop=activeLoop.loopBeats==1./32;
                input(1,10,1);
                const bool encoderLowerBound=shortLoop&&lowerStop&&activeLoop.loopBeats==1./16;
                const auto checkLoopAdjust=[&](int button,int boundary){
                    input(0,69,127);
                    input(1,72,2);
                    const bool scratched=activeLoop.jog.external()&&activeLoop.jog.scratch();
                    input(0,button,127);input(0,button,0);
                    const bool adjustReleased=scratched&&activeLoop.loopAdjust==boundary&&!activeLoop.jog.active();
                    const auto before=boundary==1?activeLoop.wave.loopStart:activeLoop.wave.loopEnd;
                    input(1,72,1);
                    const auto after=boundary==1?activeLoop.wave.loopStart:activeLoop.wave.loopEnd;
                    const bool edited=after>before&&!activeLoop.jog.active();
                    input(0,69,0);
                    const bool released=!booth->midiJogTouch[0]&&!activeLoop.jog.active();
                    input(0,button,127);input(0,button,0);
                    input(0,69,127);
                    const bool nextScratch=activeLoop.loopAdjust==0&&activeLoop.jog.external()&&activeLoop.jog.scratch();
                    input(0,69,0);
                    return adjustReleased&&edited&&released&&nextScratch&&!activeLoop.jog.active();
                };
                const bool loopInReleasesJog=checkLoopAdjust(70,1);
                const bool loopOutReleasesJog=checkLoopAdjust(71,2);
                booth->channels[2].fader.setValue(0,sendNotificationSync);
                auto& originalChannel=booth->channels[0];
                auto& bankedChannel=booth->channels[2];
                const std::array<Slider*,5> originalKnobs{&originalChannel.trim,&originalChannel.hi,
                    &originalChannel.mid,&originalChannel.low,&originalChannel.filter};
                const std::array<Slider*,5> destinationKnobs{&bankedChannel.trim,&bankedChannel.hi,
                    &bankedChannel.mid,&bankedChannel.low,&bankedChannel.filter};
                for(size_t i=0;i<destinationKnobs.size();++i){
                    destinationKnobs[i]->setValue(.2+.1*i,sendNotificationSync);
                    input(1,30+static_cast<int>(i),110);
                }
                input(0,62,127);input(0,62,0);input(0,60,127);input(0,60,0);input(1,20,96);
                auto& idleLoop=booth->decks[2];
                idleLoop.resizeLoop(128.);
                input(1,10,1);
                const bool upperStop=idleLoop.loopBeats==512.;
                input(1,10,127);
                const bool upperShrink=idleLoop.loopBeats==256.;
                input(1,10,1);
                const bool encoderUpperBound=upperStop&&upperShrink&&idleLoop.loopBeats==512.&&!idleLoop.wave.loopActive;
                bool bankKnobs=true;
                for(size_t i=0;i<destinationKnobs.size();++i){
                    const auto number=30+static_cast<int>(i);
                    const auto heldValue=destinationKnobs[i]->getValue();
                    input(1,number,100);
                    bankKnobs &= destinationKnobs[i]->getValue()==heldValue;
                    input(1,number,10);
                    bankKnobs &= destinationKnobs[i]->getValue()==heldValue;
                    input(1,number,20+static_cast<int>(i));
                    bankKnobs &= std::abs(destinationKnobs[i]->getValue()-(20.+i)/127)<.001
                              && std::abs(originalKnobs[i]->getValue()-110./127)<.001;
                }
                const bool bankLevelHeld=booth->channels[2].fader.getValue()==0&&booth->channels[0].fader.getValue()==1;
                input(1,20,0);
                const bool bankMatchesQuietly=booth->channels[2].fader.getValue()==0;
                input(1,20,64);
                const bool bank=booth->decks[2].playing&&std::abs(booth->channels[2].fader.getValue()-64./127)<.001&&booth->channels[0].fader.getValue()==1;
                booth->decks[2].transport(.5,false,true);input(0,64,127);input(0,64,0);const bool cueSet=std::abs(booth->decks[2].cuePoint-.5)<.0001&&!booth->decks[2].playing;input(0,61,127);const bool held=booth->decks[2].playing;p.disconnect();const bool disconnect=held&&!booth->decks[2].playing;
                input(1,21,95);input(0,65,127);input(0,65,0);const bool colorChoice=booth->fx.color.selectedType==4&&std::abs(booth->fx.color.parameter.getValue()-95./127)<.001;input(0,65,127);input(0,65,0);const bool colorOff=booth->fx.color.selectedType==-1;input(0,66,127);input(0,66,0);const bool color=colorChoice&&colorOff&&booth->fx.color.selectedType==5;
                p.router.releaseAll();p.router.bindings.erase(std::remove_if(p.router.bindings.begin(),p.router.bindings.end(),[](const auto& b){return b.source==syzygy::MidiPacket{0,0,62,0};}),p.router.bindings.end());syzygy::MidiBinding shiftedBank;shiftedBank.target="midi:deck-left";shiftedBank.source={0,0,62,0};shiftedBank.modifier=syzygy::MidiPacket{0,0,67,1};p.router.bind(shiftedBank);
                input(0,67,127);input(0,62,127);const bool firstShift=p.router.layers[0]==0;input(0,62,127);const bool duplicateShift=p.router.layers[0]==0;input(0,62,0);input(0,62,127);input(0,62,0);input(1,20,64);input(1,20,96);const bool heldShift=firstShift&&duplicateShift&&p.router.layers[0]==2&&std::abs(booth->channels[2].fader.getValue()-96./127)<.001&&booth->channels[0].fader.getValue()==1;input(0,67,0);p.disconnect();
                syzygy::MidiBinding plainPress;plainPress.target="d0@cdj-3000x:play";plainPress.source={0,0,68,0};p.router.bind(plainPress);auto shiftedPress=plainPress;shiftedPress.target="d0@cdj-3000x:cue";shiftedPress.modifier=syzygy::MidiPacket{0,0,67,1};p.router.bind(shiftedPress);booth->decks[2].transport(.5,false,true);
                input(0,67,127);input(0,68,127);const bool chordAudition=booth->decks[2].playing&&booth->decks[2].cueHeld;input(0,67,0);const bool chordReleased=!booth->decks[2].playing&&!booth->decks[2].cueHeld;input(0,68,127);const bool duplicateCancelled=!booth->decks[2].playing&&!booth->decks[2].cueHeld;input(0,68,0);input(0,68,127);const bool chordOwnership=chordAudition&&chordReleased&&duplicateCancelled&&booth->decks[2].playing;input(0,68,0);p.disconnect();booth->decks[2].transport(.5,false,true);
                const std::array<std::pair<Slider*,const char*>,5> auxiliaryKnobs{{
                    {&booth->fx.depth,"fx.depth"},{&booth->fx.time,"fx.time"},
                    {&booth->fx.color.parameter,"scfx.param"},{&booth->phonesLevel,"hpa.level"},
                    {&booth->phonesMix,"hpa.mix"}}};
                Array<var> auxiliaryPickup;
                bool auxiliaryPass=true;
                for(size_t i=0;i<auxiliaryKnobs.size();++i){
                    const auto [knob,key]=auxiliaryKnobs[i];
                    const auto target="mx@djm-a9:"+String(key);
                    const auto number=40+static_cast<int>(i);
                    knob->setValue(.6,dontSendNotification);
                    const auto learnPosition=knob->getValue();
                    booth->status.setText({},dontSendNotification);
                    const bool chosen=p.chooseTarget(target);
                    input(1,number,5);
                    const bool learnHint=booth->status.getText().contains("Match the hardware");
                    input(1,number,15);
                    const bool learnHeld=knob->getValue()==learnPosition;
                    input(1,number,100);
                    const bool learnCrossingSilent=knob->getValue()==learnPosition;
                    input(1,number,80);
                    const bool learnedApplies=std::abs(knob->getValue()-80./127)<.001;

                    p.disconnect();
                    knob->setValue(.35,dontSendNotification);
                    const auto reconnectPosition=knob->getValue();
                    p.router.armInputPickup({},true);
                    input(1,number,4);
                    const bool reconnectHeld=knob->getValue()==reconnectPosition;
                    input(1,number,100);
                    const bool reconnectCrossingSilent=knob->getValue()==reconnectPosition;
                    input(1,number,90);
                    const bool reconnectedApplies=std::abs(knob->getValue()-90./127)<.001;
                    auxiliaryPass&=chosen&&learnHint&&learnHeld&&learnCrossingSilent&&learnedApplies
                        &&reconnectHeld&&reconnectCrossingSilent&&reconnectedApplies;
                    auxiliaryPickup.add(syzygy::object({{"control",key},{"learnHint",learnHint},
                        {"learnHeld",learnHeld},{"learnCrossingSilent",learnCrossingSilent},
                        {"learnedApplies",learnedApplies},{"reconnectHeld",reconnectHeld},
                        {"reconnectCrossingSilent",reconnectCrossingSilent},{"reconnectedApplies",reconnectedApplies}}));
                }
                syzygy::MidiBinding relativeDepth;
                relativeDepth.target="mx@djm-a9:fx.depth";
                relativeDepth.source={1,0,45,0};
                relativeDepth.mode="relative-2c";
                p.router.bind(relativeDepth);
                p.router.armInputPickup({},true);
                booth->fx.depth.setValue(.5,dontSendNotification);
                input(1,45,4);
                const bool relativeDepthImmediate=std::abs(booth->fx.depth.getValue()-.54)<.001;
                const bool pass=play&&cue&&release&&latch&&fader&&loop&&encoderLowerBound&&encoderUpperBound&&bank&&bankLevelHeld&&bankMatchesQuietly&&bankKnobs&&disconnect&&cueSet&&color&&heldShift&&chordOwnership&&loopInReleasesJog&&loopOutReleasesJog&&auxiliaryPass&&relativeDepthImmediate;testTimer->stopTimer();
                Timer::callAfterDelay(400,[this,booth,out,pass,play,cue,release,latch,fader,loop,encoderLowerBound,encoderUpperBound,bank,bankLevelHeld,bankMatchesQuietly,bankKnobs,disconnect,cueSet,color,heldShift,chordOwnership,loopInReleasesJog,loopOutReleasesJog,auxiliaryPickup,relativeDepthImmediate]{booth->stopAudio();syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"midiDeviceOpened",false},{"playDuplicateRelease",play},{"cueAudition",cue&&release},{"cuePlayLatch",latch},{"fader",fader},{"autoLoopEncoder",loop},{"loopEncoderLowerBound",encoderLowerBound},{"loopEncoderUpperBound",encoderUpperBound},{"deckBank",bank},{"bankLevelHeld",bankLevelHeld},{"bankMatchesQuietly",bankMatchesQuietly},{"bankedMixerKnobs",bankKnobs},{"disconnectReleasesCue",disconnect},{"bankedMainCueSet",cueSet},{"soundColorMidi",color},{"heldShiftDeckBanks",heldShift},{"modifierReleaseRetainsButtonOwnership",chordOwnership},{"loopInReleasesMidiJog",loopInReleasesJog},{"loopOutReleasesMidiJog",loopOutReleasesJog},{"auxiliaryPickup",auxiliaryPickup},{"relativeDepthImmediate",relativeDepthImmediate}}));if(!pass)setApplicationReturnValue(1);quit();});return;}
                if(Time::getMillisecondCounterHiRes()-started>12000){booth->stopAudio();testTimer->stopTimer();setApplicationReturnValue(1);quit();}};testTimer->startTimer(10);return;
        }
        if(args.size()==2&&(args[0]=="--mixer-controls-test"||args[0]=="--unsupported-cue-test")){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);const bool reject=args[0]=="--unsupported-cue-test";
            booth->routing.setSelectedId(2,dontSendNotification);booth->applyMonitoring();booth->startSimulation(out.withFileExtension("ipc.json"),reject?2:4);
            const auto started=Time::getMillisecondCounterHiRes();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,reject,started]{
                if(reject&&!booth->engine.running()){
                    const bool pass=!booth->audioReady&&booth->status.getText().startsWith("Private CUE requires");syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"unsupportedPrivateCueRejected",pass}}));if(!pass)setApplicationReturnValue(1);testTimer->stopTimer();quit();return;}
                if(!reject&&booth->audioReady){for(auto& c:booth->channels){c.trim.setValue(.6,sendNotificationSync);c.hi.setValue(.25,sendNotificationSync);c.mid.setValue(.35,sendNotificationSync);c.low.setValue(.45,sendNotificationSync);c.filter.setValue(.7,sendNotificationSync);c.fader.setValue(.4,sendNotificationSync);}
                    booth->channels[1].cue.setToggleState(true,dontSendNotification);booth->channels[1].cue.onClick();booth->phonesMix.setValue(.5,sendNotificationSync);booth->phonesLevel.setValue(.6,sendNotificationSync);booth->master.setValue(.75,sendNotificationSync);
                    booth->stopAudio();syzygy::writeJson(out,syzygy::object({{"status","PASS"},{"simulation",true},{"audioDeviceOpened",false},{"scope","UI commands into four-channel fake engine, not physical CUE"}}));testTimer->stopTimer();quit();return;}
                if(Time::getMillisecondCounterHiRes()-started>8000){booth->stopAudio();setApplicationReturnValue(1);testTimer->stopTimer();quit();}};testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--native-four-deck-audio-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);
            for(size_t d=0;d<4;++d){auto t=std::make_shared<Track>();t->pcm=booth->tempRoot.getChildFile("four-"+String(static_cast<int>(d))+".f32");t->frames=24000*12;t->sampleRate=24000;t->channels=2;t->duration=12;t->bpm=120;t->grid={120,0,{},false};
                {FileOutputStream samples(t->pcm);for(int c=0;c<2;++c)for(int i=0;i<t->frames;++i)samples.writeFloat(static_cast<float>(.02*std::sin(i*2*MathConstants<double>::pi*220*(d+1)/24000)));}
                booth->channels[d].fader.setValue(1,dontSendNotification);booth->mt[d].setToggleState(false,dontSendNotification);booth->decks[d].show(t);}
            booth->startMutedCheck();const auto started=Time::getMillisecondCounterHiRes();struct Checks {int stage=-1;bool capturing=false;double at=0;Array<var> rows;};auto checks=std::make_shared<Checks>();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,checks]{const auto now=Time::getMillisecondCounterHiRes();
                if(checks->stage==-1&&booth->audioReady&&std::all_of(booth->decks.begin(),booth->decks.end(),[](const Deck& d){return d.engineReady;})){
                    for(auto& d:booth->decks)d.play.onClick();checks->stage=0;checks->at=now;}
                else if(checks->stage>=0&&!checks->capturing&&now-checks->at>250){booth->engine.beginProgrammeCapture();checks->capturing=true;checks->at=now;}
                else if(checks->capturing&&now-checks->at>600){const auto data=booth->engine.programmeCapture();const auto state=booth->engine.snapshot();Array<var> amplitudes;
                    for(double f:{220.,440.,660.,880.}){double re=0,im=0;for(size_t i=0;i<data.size();++i){const auto a=i*2*MathConstants<double>::pi*f/state.rate;re+=data[i]*std::cos(a);im+=data[i]*std::sin(a);}amplitudes.add(data.empty()?0:2*std::hypot(re,im)/data.size());}
                    checks->rows.add(syzygy::object({{"closedChannel",checks->stage-1},{"frames",static_cast<int>(data.size())},{"tones",amplitudes}}));checks->capturing=false;
                    if(++checks->stage==5){booth->stopAudio();testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status",state.mainsPeak<1e-8?"CAPTURED":"FAIL"},{"simulation",false},{"audioDeviceOpened",true},{"audiblePlayback",false},{"outputGates","hold=0, mainOut=0"},{"mainsPeak",state.mainsPeak},{"rows",checks->rows}}));quit();return;}
                    for(size_t i=0;i<4;++i)booth->channels[i].fader.setValue(static_cast<int>(i)==checks->stage-1?0:1,sendNotificationSync);checks->at=now;}
                if(now-started>20000){booth->stopAudio();testTimer->stopTimer();setApplicationReturnValue(1);quit();}};testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--fx-controls-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.getParentDirectory().createDirectory();booth->startSimulation(out.withFileExtension("ipc.json"));const auto started=Time::getMillisecondCounterHiRes();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,beforeTempoEdit=var{},tempoEditStart=0.]() mutable {
                if(booth->audioReady){auto& f=booth->fx;
                if(beforeTempoEdit.isVoid()){
                    f.automatic.setToggleState(false,dontSendNotification);
                    f.automatic.onClick();
                    beforeTempoEdit=booth->fxGridObservation;
                    tempoEditStart=Time::getMillisecondCounterHiRes();
                    return;
                }
                if(Time::getMillisecondCounterHiRes()-tempoEditStart<300)return;
                f.bpm.setValue(160,sendNotificationSync);
                const auto afterTempoEdit=booth->fxGridObservation;
                const auto elapsed=(static_cast<int64>(afterTempoEdit["nativeAt"])-static_cast<int64>(beforeTempoEdit["nativeAt"]))*1e-9;
                const auto expectedPhase=static_cast<double>(beforeTempoEdit["phase"])+elapsed*static_cast<double>(beforeTempoEdit["bps"]);
                const auto tempoEditPhaseError=std::abs(static_cast<double>(afterTempoEdit["phase"])-expectedPhase);
                const bool manualPhaseContinuous=elapsed>=.25&&std::abs(static_cast<double>(afterTempoEdit["bps"])-160./60)<1e-9
                    &&tempoEditPhaseError<.001;
                f.automatic.setToggleState(true,dontSendNotification);
                f.automatic.onClick();
                f.effect.setSelectedId(1,dontSendNotification);bool ordered=true;for(int i=2;i<=17;++i){f.effect.step(1);ordered&=f.effect.getSelectedId()==i;}f.effect.step(1);ordered&=f.effect.getSelectedId()==17;for(int i=16;i>=1;--i){f.effect.step(-1);ordered&=f.effect.getSelectedId()==i;}f.effect.step(-1);ordered&=f.effect.getSelectedId()==1;
                syzygy::MidiRouter effectMidi;
                effectMidi.emit=[booth](const auto& event){booth->midiAction(event);};
                syzygy::MidiBinding encoder;
                encoder.target="mx@djm-a9:fx.select";
                encoder.source={1,0,7,0};
                encoder.mode="relative-2c";
                encoder.sensitivity=.5;
                effectMidi.bind(encoder);
                auto absolute=encoder;
                absolute.source.number=8;
                absolute.mode="absolute";
                effectMidi.bind(absolute);
                f.effect.setSelectedId(4,dontSendNotification);
                effectMidi.accept({1,0,7,1});
                const bool firstHalfHolds=f.effect.getSelectedId()==4;
                effectMidi.accept({1,0,7,1});
                const bool fractionalFxEncoder=firstHalfHolds&&f.effect.getSelectedId()==5;
                effectMidi.accept({1,0,7,1});
                effectMidi.accept({1,0,8,56});
                effectMidi.accept({1,0,7,1});
                const bool directSelectionClearsRemainder=f.effect.getSelectedId()==8;
                f.effect.setSelectedId(17,dontSendNotification);
                effectMidi.accept({1,0,7,1});
                effectMidi.accept({1,0,7,127});
                const bool reverseHalfHolds=f.effect.getSelectedId()==17;
                effectMidi.accept({1,0,7,127});
                const bool reversalAtFxLimit=reverseHalfHolds&&f.effect.getSelectedId()==16;
                f.assign[0].setToggleState(true,dontSendNotification);f.assign[0].onClick();f.assign[2].setToggleState(true,dontSendNotification);f.assign[2].onClick();bool assignment=!f.assign[4].getToggleState()&&f.assign[0].getToggleState()&&f.assign[2].getToggleState();
                f.assign[4].setToggleState(true,dontSendNotification);f.assign[4].onClick();for(size_t i=0;i<4;++i)assignment&=!f.assign[i].getToggleState();
                booth->decks[1].grid.value={128,.25,{},false};booth->decks[1].playbackRate=1.02;f.source.setSelectedId(2,sendNotificationSync);const bool autoTempo=std::abs(f.effectiveBpm()-130.56)<.001;f.source.setSelectedId(1,sendNotificationSync);
                f.effect.setSelectedId(17,sendNotificationSync);f.beats.setSelectedId(5,sendNotificationSync);f.time.setValue(.6,sendNotificationSync);f.depth.setValue(.7,sendNotificationSync);f.frequency[0].setToggleState(false,dontSendNotification);f.frequency[0].onClick();
                f.automatic.setToggleState(false,dontSendNotification);f.automatic.onClick();f.bpm.setValue(135,sendNotificationSync);f.on.setToggleState(true,dontSendNotification);f.on.onClick();
                const bool manual=f.effectiveBpm()==135&&f.bpm.isEnabled();

                const auto priorFx=f.controlValues();
                const auto priorColor=f.color.controlValues();
                booth->startShared(syzygy::object({{"service","http://127.0.0.1:1"},{"mode","join"},
                    {"code","AAAAAAAAAA"},{"peer","fxcheck"},{"sharedTracks",true}}));
                booth->midiAction({"mx@djm-a9:fx.onoff","down"});
                const bool pendingBeatReverted=f.controlValues()==priorFx&&
                    booth->status.getText().contains("Wait for shared FX")&&
                    !booth->shared->journal.winner("fx.on").isObject();
                booth->midiAction({"mx@djm-a9:scfx.space","down"});
                const bool pendingColorReverted=f.color.controlValues()==priorColor&&
                    booth->status.getText().contains("Wait for shared Color FX")&&
                    !booth->shared->journal.winner("scfx.type").isObject();

                booth->shared->control("fx.depth",.42);
                booth->midiAction({"mx@djm-a9:fx.depth","abs",.15});
                const bool partialStateWins=std::abs(f.depth.getValue()-.42)<1e-6&&
                    booth->shared->journal.winner("fx.depth")["value"]==var(.42);
                for(const auto& [path,value]:priorFx)booth->shared->control(path,value);
                for(const auto& [path,value]:priorColor)booth->shared->control(path,value);
                booth->midiAction({"mx@djm-a9:fx.depth","abs",.27});
                booth->midiAction({"mx@djm-a9:scfx.space","down"});
                const bool readyEditsApply=std::abs(f.depth.getValue()-.27)<1e-6&&f.color.selectedType==0&&
                    std::abs(static_cast<double>(booth->shared->journal.winner("fx.depth")["value"])-.27)<1e-6&&
                    static_cast<int>(booth->shared->journal.winner("scfx.type")["value"])==0;
                booth->shared->stop();
                testTimer->stopTimer();
                const bool pass=manualPhaseContinuous&&ordered&&fractionalFxEncoder&&directSelectionClearsRemainder&&reversalAtFxLimit&&assignment&&manual&&autoTempo&&pendingBeatReverted&&
                    pendingColorReverted&&partialStateWins&&readyEditsApply;
                Timer::callAfterDelay(400,[this,booth,out,pass,ordered,assignment,manual,autoTempo,
                    fractionalFxEncoder,directSelectionClearsRemainder,reversalAtFxLimit,manualPhaseContinuous,tempoEditPhaseError,
                    pendingBeatReverted,pendingColorReverted,partialStateWins,readyEditsApply]{booth->stopAudio();syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},{"effectOrderAndWheelBounds",ordered},{"fractionalFxEncoder",fractionalFxEncoder},{"directSelectionClearsRemainder",directSelectionClearsRemainder},{"reversalAtFxLimit",reversalAtFxLimit},{"assignmentInterlock",assignment},{"manualBpm",manual},{"manualPhaseContinuous",manualPhaseContinuous},{"tempoEditPhaseErrorBeats",tempoEditPhaseError},{"automaticTempoFollowsPitch",autoTempo},{"pendingBeatFxKeepsState",pendingBeatReverted},{"pendingColorFxKeepsState",pendingColorReverted},{"partialStateKeepsWinner",partialStateWins},{"readyEditsApply",readyEditsApply}}));if(!pass)setApplicationReturnValue(1);quit();});return;}
                if(Time::getMillisecondCounterHiRes()-started>8000){booth->stopAudio();testTimer->stopTimer();setApplicationReturnValue(1);quit();}};testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--native-fx-audio-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);
            auto track=std::make_shared<Track>();track->pcm=booth->tempRoot.getChildFile("fx-tones.f32");track->frames=24000*55;track->sampleRate=24000;track->channels=2;track->duration=55;track->grid={120,0,{},false};track->bpm=120;
            {FileOutputStream samples(track->pcm);for(int c=0;c<2;++c)for(int i=0;i<track->frames;++i)samples.writeFloat(static_cast<float>(.04*(1+.6*std::sin(i*2*MathConstants<double>::pi*3/24000))*std::sin(i*2*MathConstants<double>::pi*(c?660:440)/24000)));}
            booth->decks[0].show(track);booth->mt[0].setToggleState(false,dontSendNotification);booth->channels[0].fader.setValue(1,dontSendNotification);booth->fxOpen=true;booth->fx.setVisible(true);booth->resized();booth->startMutedCheck();const auto started=Time::getMillisecondCounterHiRes();
            struct Checks{int stage=-1;bool capturing=false;double at=0;Array<var> rows;};auto checks=std::make_shared<Checks>();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,checks]{const auto now=Time::getMillisecondCounterHiRes();const auto configure=[&]{
                auto& f=booth->fx;f.on.setToggleState(checks->stage>0&&checks->stage<19,dontSendNotification);f.effect.setSelectedId(jlimit(1,17,checks->stage),dontSendNotification);f.depth.setValue(.65,dontSendNotification);f.beats.setSelectedId(4,dontSendNotification);
                for(auto& b:f.assign)b.setToggleState(false,dontSendNotification);f.assign[checks->stage==18?0:4].setToggleState(true,dontSendNotification);
                if(checks->stage==18)f.effect.setSelectedId(2,dontSendNotification);booth->applyFx();checks->at=now;};
                if(checks->stage==-1&&booth->audioReady&&booth->decks[0].engineReady){booth->decks[0].play.onClick();checks->stage=0;configure();}
                else if(checks->stage>=0&&!checks->capturing&&now-checks->at>450){booth->engine.beginProgrammeCapture();checks->capturing=true;checks->at=now;}
                else if(checks->capturing&&now-checks->at>600){const auto data=booth->engine.programmeCapture();double energy=0,peak=0;bool finite=true;for(float v:data){finite&=std::isfinite(v);energy+=v*v;peak=std::max(peak,std::abs(static_cast<double>(v)));}
                    checks->rows.add(syzygy::object({{"stage",checks->stage},{"effect",booth->fx.effect.getText()},{"frames",static_cast<int>(data.size())},{"finite",finite},{"peak",peak},{"rms",data.empty()?0:std::sqrt(energy/data.size())}}));checks->capturing=false;
                    if(++checks->stage<20)configure();else {const auto state=booth->engine.snapshot();booth->stopAudio();testTimer->stopTimer();out.getParentDirectory().createDirectory();
                        auto png=out.withFileExtension("png");FileOutputStream image(png);PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),image);
                        syzygy::writeJson(out,syzygy::object({{"status",state.mainsPeak<1e-8&&state.error.isEmpty()?"CAPTURED":"FAIL"},{"simulation",false},{"audioDeviceOpened",true},{"audiblePlayback",false},{"outputGates","hold=0, mainOut=0"},{"mainsPeak",state.mainsPeak},{"device",state.device},{"rows",checks->rows}}));quit();return;}}
                if(now-started>45000){booth->stopAudio();testTimer->stopTimer();setApplicationReturnValue(1);quit();}};testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--native-mixer-audio-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);
            auto track=std::make_shared<Track>();track->pcm=booth->tempRoot.getChildFile("mixer-tones.f32");track->frames=24000*30;track->sampleRate=24000;track->channels=2;track->duration=30;track->grid={120,0,{},false};track->bpm=120;
            {FileOutputStream samples(track->pcm);for(int c=0;c<2;++c)for(int i=0;i<track->frames;++i)samples.writeFloat(static_cast<float>(.025*(std::sin(i*2*MathConstants<double>::pi*100/24000)+std::sin(i*2*MathConstants<double>::pi*1000/24000)+std::sin(i*2*MathConstants<double>::pi*8000/24000))));}
            booth->decks[0].show(track);booth->mt[0].setToggleState(false,dontSendNotification);booth->startMutedCheck();const auto started=Time::getMillisecondCounterHiRes();
            struct Checks {int stage=-1;bool capturing=false;double at=0;Array<var> rows;};auto checks=std::make_shared<Checks>();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,checks]{const auto now=Time::getMillisecondCounterHiRes();auto& c=booth->channels[0];
                const auto configure=[&](int stage){for(auto* s:{&c.trim,&c.hi,&c.mid,&c.low,&c.filter})s->setValue(.5,sendNotificationSync);c.fader.setValue(1,sendNotificationSync);
                    if(stage==1)c.fader.setValue(0,sendNotificationSync);if(stage==2)c.fader.setValue(.5,sendNotificationSync);if(stage==3)c.low.setValue(0,sendNotificationSync);if(stage==4)c.mid.setValue(0,sendNotificationSync);if(stage==5)c.hi.setValue(0,sendNotificationSync);if(stage==6)c.filter.setValue(.2,sendNotificationSync);if(stage==7)c.filter.setValue(.8,sendNotificationSync);if(stage==8)c.trim.setValue(.25,sendNotificationSync);checks->at=now;};
                if(checks->stage==-1&&booth->audioReady&&booth->decks[0].engineReady){booth->decks[0].play.onClick();checks->stage=0;configure(0);}
                else if(checks->stage>=0&&!checks->capturing&&now-checks->at>250){booth->engine.beginProgrammeCapture();checks->capturing=true;checks->at=now;}
                else if(checks->capturing&&now-checks->at>550){const auto data=booth->engine.programmeCapture();const auto rate=booth->engine.snapshot().rate;double energy=0;Array<var> amplitudes;
                    for(float v:data)energy+=v*v;for(double f:{100.,1000.,8000.}){double re=0,im=0;for(size_t i=0;i<data.size();++i){const auto angle=i*2*MathConstants<double>::pi*f/rate;re+=data[i]*std::cos(angle);im+=data[i]*std::sin(angle);}amplitudes.add(data.empty()?0:2*std::hypot(re,im)/data.size());}
                    const char* names[]{"unity","fader-off","fader-half","low-cut","mid-cut","high-cut","filter-low","filter-high","trim-low"};checks->rows.add(syzygy::object({{"case",names[checks->stage]},{"frames",static_cast<int>(data.size())},{"rms",data.empty()?0:std::sqrt(energy/data.size())},{"tones",amplitudes}}));
                    checks->capturing=false;if(++checks->stage<9)configure(checks->stage);else {const auto state=booth->engine.snapshot();booth->stopAudio();testTimer->stopTimer();syzygy::writeJson(out,syzygy::object({{"status",checks->rows.size()==9&&state.mainsPeak<1e-8?"CAPTURED":"FAIL"},{"audiblePlayback",false},{"audioDeviceOpened",true},{"simulation",false},{"outputGates","hold=0, mainOut=0"},{"rows",checks->rows},{"mainsPeak",state.mainsPeak},{"device",state.device}}));quit();return;}}
                if(now-started>25000){booth->stopAudio();testTimer->stopTimer();setApplicationReturnValue(1);quit();}};testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--muted-live-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);
            auto track=std::make_shared<Track>();track->pcm=booth->tempRoot.getChildFile("muted-live.f32");track->frames=192000;track->sampleRate=24000;track->channels=2;track->duration=8;track->grid={120,0,{},false};track->bpm=120;
            {FileOutputStream samples(track->pcm);for(int c=0;c<2;++c)for(int i=0;i<192000;++i)samples.writeFloat(static_cast<float>(.1*std::sin(i*2*MathConstants<double>::pi*(c?660:440)/24000)));}
            booth->decks[0].show(track);booth->startMutedCheck();const auto started=Time::getMillisecondCounterHiRes();
            struct Checks {int phase=0;double at=0,last=0;bool advance=false,rate=false,seek=false,seekDisplay=false,hot=false,loop=false,grid=false,pause=false;Array<var> samples;};
            auto checks=std::make_shared<Checks>();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,checks]{const auto now=Time::getMillisecondCounterHiRes();auto& d=booth->decks[0];auto state=booth->engine.snapshot();
                const auto sample=[&](const char* name){checks->samples.add(syzygy::object({{"phase",name},{"pos",state.decks[0].pos},{"playing",state.decks[0].playing}}));};
                const auto next=[&]{++checks->phase;checks->at=now;};
                if(checks->phase==0&&booth->audioReady&&d.engineReady){d.play.onClick();next();}
                else if(checks->phase==1&&now-checks->at>650){sample("play");checks->advance=state.decks[0].playing&&state.decks[0].pos>.1;checks->last=booth->position(0);booth->rate[0].setValue(1.25,sendNotificationSync);next();}
                else if(checks->phase==2&&now-checks->at>850){sample("rate 1.25");const auto delta=booth->position(0)-checks->last;checks->rate=delta>.6&&delta<1.5;d.seek(2);checks->seekDisplay=std::abs(booth->position(0)-2)<.03;next();}
                else if(checks->phase==3&&now-checks->at>400){sample("seek 2");checks->seek=state.decks[0].pos>2.1&&state.decks[0].pos<2.8;d.wave.hotCues[0]=1;d.refreshHot();d.hot[0].onClick();next();}
                else if(checks->phase==4&&now-checks->at>400){sample("hot cue 1");checks->hot=state.decks[0].pos>=1&&state.decks[0].pos<1.8;
                    const auto count=booth->transportCommands;d.grid.bpm.setText("125",false);d.grid.bpm.onTextChange();checks->grid=d.playing&&d.wave.bpm==125&&booth->transportCommands==count;d.grid.reset.onClick();
                    d.seek(1);d.quantize.setToggleState(false,dontSendNotification);d.loopA.onClick();d.loopHalf.onClick();next();}
                else if(checks->phase==5&&now-checks->at>1350){sample("loop 1 to 2");checks->loop=state.decks[0].pos>=1&&state.decks[0].pos<2.01;d.play.onClick();next();}
                else if(checks->phase==6&&now-checks->at>450){sample("pause");checks->pause=!state.decks[0].playing;checks->phase=7;}
                if(checks->phase==7||now-started>15000||!state.error.isEmpty()){
                    testTimer->stopTimer();const bool pass=checks->advance&&checks->rate&&checks->seek&&checks->seekDisplay&&checks->hot&&checks->loop&&checks->grid&&checks->pause&&state.programmePeak>1e-4&&state.mainsPeak<1e-8&&state.error.isEmpty();
                    booth->stopAudio();syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",false},{"audioDeviceOpened",true},{"audiblePlayback",false},
                        {"outputGates","hold=0, mainOut=0; programme tap active"},{"device",state.device},{"rate",state.rate},{"positionSec",state.decks[0].pos},
                        {"play",checks->advance},{"rateChange",checks->rate},{"seek",checks->seek},{"seekDisplayImmediate",checks->seekDisplay},{"hotCue",checks->hot},{"loop",checks->loop},{"gridLiveWithoutTransport",checks->grid},{"pause",checks->pause},
                        {"samples",checks->samples},{"programmePeak",state.programmePeak},{"mainsPeak",state.mainsPeak},{"tapFrames",state.programmeFrames},{"error",state.error}}));
                    if(!pass)setApplicationReturnValue(1);quit();}
            };testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--native-controls-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);out.createDirectory();
            auto track=std::make_shared<Track>();track->pcm=booth->tempRoot.getChildFile("control-test.f32");track->frames=192000;track->sampleRate=24000;track->channels=2;track->duration=8;track->grid={120,0,{},false};track->bpm=120;track->identity=String::repeatedString("a",64);track->bands.resize(3600,32);
            {FileOutputStream samples(track->pcm);for(int c=0;c<2;++c)for(int i=0;i<192000;++i)samples.writeFloat(static_cast<float>(.3*std::sin(i*2*MathConstants<double>::pi*(c?660:440)/24000)));}
            booth->decks[0].show(track);booth->startSimulation(out.getChildFile("ipc.json"));
            const auto started=Time::getMillisecondCounterHiRes();auto markerSent=std::make_shared<bool>(false);testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,out,started,markerSent]{
                if(Time::getMillisecondCounterHiRes()-started>10000){syzygy::writeJson(out.getChildFile("result.json"),syzygy::object({{"status","FAIL"},{"error","Simulated engine startup timed out"}}));setApplicationReturnValue(1);testTimer->stopTimer();quit();return;}
                auto& d=booth->decks[0];if(booth->audioReady&&!d.engineReady&&!*markerSent){*markerSent=true;booth->channels[0].fader.setValue(.65,sendNotificationSync);}if(!d.engineReady||!booth->audioReady)return;testTimer->stopTimer();
                d.setPosition(.25);d.play.onClick();const auto count=booth->transportCommands;
                d.grid.bpm.setText("125",false);d.grid.bpm.onTextChange();const bool gridLive=d.wave.bpm==125&&d.playing&&booth->transportCommands==count;
                d.grid.earlier.onClick();d.grid.undo.onClick();d.grid.reset.onClick();const bool reset=d.wave.bpm==120&&d.wave.firstBeat==0;
                d.hot[0].onClick();const bool cueSet=d.wave.hotCues[0].has_value();d.hot[0].onClick();
                d.quantize.setToggleState(true,dontSendNotification);d.loopA.onClick();d.loopHalf.onClick();d.loopTwice.onClick();d.loop.onClick();
                booth->rate[0].setValue(1.01,sendNotificationSync);booth->channels[0].fader.setValue(.4,sendNotificationSync);
                booth->mt[0].setToggleState(false,dontSendNotification);booth->mt[0].onClick();d.play.onClick();
                booth->stopAudio();const bool pass=gridLive&&reset&&cueSet;
                syzygy::writeJson(out.getChildFile("result.json"),syzygy::object({{"status",pass?"PASS":"FAIL"},{"simulation",true},{"audioDeviceOpened",false},
                    {"gridLiveWithoutTransport",gridLive},{"controlSentDuringUpload",*markerSent},{"gridReset",reset},{"hotCueSet",cueSet},{"transportCommands",static_cast<juce::int64>(booth->transportCommands)},{"pcmFrames",192000}}));
                if(!pass)setApplicationReturnValue(1);quit();};testTimer->startTimer(10);return;
        }
        if(args.size()==2&&args[0]=="--mixer-layout-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);Array<var> rows;bool pass=true;
            const bool defaultCompact=booth->viewPreferences.sections==syzygy::BoothViewPreferences::compact
                &&!booth->decks[0].deckPanel.isVisible();
            booth->applyViewCommand(10);
            const auto uiFont=booth->skin.getTextButtonFont(booth->settingsButton,30).getTypefacePtr()->getName();
            const auto titleFace=Font(FontOptions(20.f,Font::bold)).getTypefacePtr();
            const auto titleFont=titleFace->getName();
            const auto italicFace=Font(FontOptions(14.f,Font::italic)).getTypefacePtr();
            const auto boldItalicFace=Font(FontOptions(14.f,Font::bold|Font::italic)).getTypefacePtr();
            const auto& symbols=booth->skin.symbols;
            const bool transportSymbols=symbols&&symbols->getNominalGlyphForCodepoint(Skin::playSymbol)
                &&symbols->getNominalGlyphForCodepoint(Skin::pauseSymbol)
                &&symbols->getNominalGlyphForCodepoint(Skin::recordSymbol);
            pass&=uiFont=="Chakra Petch"&&titleFont==uiFont&&titleFace->getStyle()=="Bold"
                &&italicFace->getName()==uiFont&&italicFace->getStyle()=="Italic"
                &&boldItalicFace->getName()==uiFont&&boldItalicFace->getStyle()=="Bold Italic"&&transportSymbols;
            for(const auto size:std::array<Point<int>,4>{{{1024,650},{1366,768},{1440,900},{1920,1080}}})for(bool single:{false,true})for(bool grid:{false,true})for(bool effects:{false,true})for(bool library:{false,true}){
                booth->libraryOpen=library;booth->fxOpen=effects;booth->fx.setVisible(effects);booth->singleDeck=single;booth->focused=0;booth->decks[0].gridOpen=grid;booth->decks[0].grid.setVisible(grid);booth->setSize(size.x,size.y);booth->resized();for(auto& d:booth->decks)d.resized();
                const std::array<Component*,7> toolbar{&booth->heading,&booth->settingsButton,&booth->recordButton,&booth->fxButton,&booth->layoutButton,&booth->libraryButton,&booth->audioSummary};
                bool valid=true;for(size_t i=0;i<toolbar.size();++i){valid&=booth->getLocalBounds().contains(toolbar[i]->getBounds())&&!toolbar[i]->getBounds().isEmpty();for(size_t j=i+1;j<toolbar.size();++j)valid&=!toolbar[i]->getBounds().intersects(toolbar[j]->getBounds());}
                const auto libraryBounds=booth->libraryButton.getBounds();
                valid&=booth->libraryButton.getButtonText()=="LIBRARY"
                    &&std::abs(libraryBounds.getCentreX()-size.x/2)<=1
                    &&libraryBounds.getBottom()>=size.y-8
                    &&!libraryBounds.intersects(booth->crossfader.getBounds())
                    &&booth->crossfader.position.getWidth()>20;
                const auto focusBounds=booth->deckFocus.getBounds();
                valid&=booth->deckFocus.isVisible()==single;
                if(single){
                    valid&=booth->getLocalBounds().contains(focusBounds)&&focusBounds.getWidth()>=80
                        &&booth->deckFocus.getSelectedId()==1;
                    for(auto* item:toolbar)valid&=!focusBounds.intersects(item->getBounds());
                }
                int minFaderHeight=booth->channels[0].fader.getHeight();
                bool retryPlacement=true,deckPanels=true,rotaryChannelLevels=true;
                int primaryWidth=size.x,primaryHeight=size.y,bankWidth=size.x;
                for(size_t i=0;i<(single?1u:4u);++i){auto& d=booth->decks[i];auto& c=booth->channels[i];valid&=d.wave.getHeight()>=20&&c.fader.getHeight()>=32&&d.getLocalBounds().contains(d.wave.getBounds())&&c.getLocalBounds().contains(c.fader.getBounds());
                    minFaderHeight=juce::jmin(minFaderHeight,c.fader.getHeight());
                    valid&=c.meter.getHeight()==c.fader.getHeight()&&!c.fader.getBounds().intersects(c.meter.getBounds());
                    rotaryChannelLevels&=c.fader.getWidth()==c.fader.getHeight()&&c.fader.getDoubleClickReturnValue()==1.
                        &&c.levelLabel.getText()=="LEVEL"&&!c.levelLabel.getBounds().intersects(c.fader.getBounds());
                    for(auto* knob:{&c.fader,&c.trim,&c.hi,&c.mid,&c.low,&c.filter})
                        rotaryChannelLevels&=knob->getSliderStyle()==Slider::RotaryVerticalDrag
                            &&c.getLocalBounds().contains(knob->getBounds())&&!knob->getBounds().intersects(c.cue.getBounds());
                    if(d.gridOpen)valid&=d.grid.constant.getWidth()>=40&&d.grid.getLocalBounds().contains(d.grid.constant.getBounds());
                    const std::array<Component*,6> footer{&booth->mt[i],&d.minus,&d.plus,&booth->rate[i],&booth->tempoReset[i],&booth->tempoRange[i]};
                    for(size_t x=0;x<footer.size();++x){
                        valid&=footer[x]->isVisible()&&booth->getLocalBounds().contains(footer[x]->getBounds())&&!footer[x]->getBounds().isEmpty();
                        for(size_t y=x+1;y<footer.size();++y)valid&=!footer[x]->getBounds().intersects(footer[y]->getBounds());
                    }
                    const std::array<Component*,6> primary{&d.play,&d.cueButton,&d.loopA,&d.loopB,&d.loop,&d.edit};
                    const auto playBounds=d.play.getBounds();
                    const auto waveBounds=d.wave.getBounds();
                    const std::array<std::vector<Component*>,4> panels{{
                        {&d.hot[0],&d.hot[1],&d.hot[2],&d.hot[3],&d.hot[4],&d.hot[5],&d.hot[6],&d.hot[7]},
                        {&d.autoLoop,&d.loopSize,&d.loopHalf,&d.loopTwice},
                        {&d.jumpBack,&d.jumpSize,&d.jumpForward},
                        {&d.vinyl,&d.quantize,&d.quantizeDivision,&d.unload}
                    }};
                    for(size_t panel=0;panel<panels.size();++panel){
                        d.deckPanel.setSelectedId(static_cast<int>(panel+1),dontSendNotification);
                        d.resized();
                        deckPanels&=d.play.getBounds()==playBounds&&d.wave.getBounds()==waveBounds;
                        std::vector<Component*> visible(primary.begin(),primary.end());
                        visible.push_back(&d.deckPanel);
                        for(size_t j=0;j<panels.size();++j)for(auto* control:panels[j]){
                            deckPanels&=control->isVisible()==(j==panel);
                            if(j==panel){visible.push_back(control);bankWidth=jmin(bankWidth,control->getWidth());}
                        }
                        for(size_t j=0;j<visible.size();++j){
                            const auto bounds=visible[j]->getBounds();
                            deckPanels&=d.getLocalBounds().contains(bounds)&&bounds.getWidth()>=25&&bounds.getHeight()>=27&&!bounds.intersects(d.wave.getBounds());
                            for(size_t k=j+1;k<visible.size();++k)deckPanels&=!bounds.intersects(visible[k]->getBounds());
                        }
                        for(auto* control:primary){
                            deckPanels&=control->isVisible();
                            primaryWidth=jmin(primaryWidth,control->getWidth());
                            primaryHeight=jmin(primaryHeight,control->getHeight());
                        }
                    }
                    d.deckPanel.setSelectedId(1,dontSendNotification);
                    d.resized();
                    const auto fullStatus=d.metadata.getBounds();
                    d.showTransferRetry(true);
                    const auto retry=d.retryTransfer.getBounds();
                    retryPlacement&=d.retryTransfer.isVisible()&&retry.getWidth()>=100&&retry.getHeight()>=15
                        &&fullStatus.contains(retry)&&!d.metadata.getBounds().intersects(retry)
                        &&!d.wave.getBounds().intersects(retry)&&!d.play.getBounds().intersects(retry);
                    d.showTransferRetry(false);
                    retryPlacement&=d.metadata.getBounds()==fullStatus;
                }
                valid&=retryPlacement&&deckPanels&&rotaryChannelLevels&&primaryWidth>=32&&primaryHeight>=32;
                valid&=booth->getLocalBounds().contains(booth->library.getBounds())&&booth->getLocalBounds().contains(booth->outputDevice.getBounds());
                if(booth->library.isVisible()){
                    const auto& table=booth->library.table;
                    valid&=table.getHeight()-table.getHeaderHeight()>=table.getRowHeight();
                }
                if(effects){valid&=booth->fx.getLocalBounds().contains(booth->fx.color.getBounds());for(auto& b:booth->fx.color.select)valid&=booth->fx.color.getLocalBounds().contains(b.getBounds());valid&=booth->fx.color.getLocalBounds().contains(booth->fx.color.parameter.getBounds());for(auto& b:booth->fx.color.select)for(auto* knob:{&booth->fx.time,&booth->fx.depth})valid&=!booth->fx.getLocalArea(&booth->fx.color,b.getBounds()).intersects(knob->getBounds());}if(effects)for(auto* c:std::initializer_list<Component*>{&booth->fx.effect,&booth->fx.on,&booth->fx.depth,&booth->fx.time,&booth->fx.beats,&booth->fx.assign[4],&booth->fx.frequency[2]})valid&=booth->fx.getLocalBounds().contains(c->getBounds());
                if(size.x==1024&&!single&&effects&&library){
                    const auto snapshot=grid?out.withFileExtension("png"):out.getSiblingFile(out.getFileNameWithoutExtension()+"-library-fx.png");
                    FileOutputStream png(snapshot);PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);
                }
                pass&=valid;rows.add(syzygy::object({{"fx",effects},{"width",size.x},{"height",size.y},{"single",single},{"grid",grid},{"library",library},{"pass",valid},{"waveHeight",booth->decks[0].wave.getHeight()},{"faderHeight",minFaderHeight},{"rotaryChannelLevels",rotaryChannelLevels},{"retryPlacement",retryPlacement},{"deckPanels",deckPanels},{"primaryWidth",primaryWidth},{"primaryHeight",primaryHeight},{"bankWidth",bankWidth}}));
            }
            auto& deck=booth->decks[0];
            booth->singleDeck=false;
            deck.gridOpen=false;deck.grid.setVisible(false);
            booth->setSize(1024,650);
            booth->fxOpen=true;booth->fx.setVisible(true);
            booth->decks[0].edit.onClick();
            const auto topWaveHeight=booth->decks[0].wave.getHeight();
            booth->decks[2].edit.onClick();
            const bool gridRowFollowsDeck=topWaveHeight>=20&&!booth->decks[0].gridOpen
                &&booth->decks[2].gridOpen&&booth->decks[2].wave.getHeight()>=20;
            pass&=gridRowFollowsDeck;
            booth->library.roots={booth->tempRoot};
            booth->libraryOpen=false;
            booth->resized();
            auto& editingDeck=booth->decks[2];
            const auto beforeBrowse=booth->transportCommands;
            editingDeck.onUsb();
            const auto usableLibrary=[booth]{
                const auto& table=booth->library.table;
                return booth->library.isVisible()&&table.getHeight()-table.getHeaderHeight()>=table.getRowHeight();
            };
            const bool deckBrowseShowsLibrary=booth->singleDeck&&booth->focused==2&&booth->library.target.getSelectedId()==3
                &&editingDeck.gridOpen&&editingDeck.grid.isVisible()&&editingDeck.wave.getHeight()>=50
                &&booth->fx.isVisible()&&usableLibrary()&&booth->transportCommands==beforeBrowse;
            booth->setSingleDeck(false);
            const bool libraryWasCollapsed=booth->libraryOpen&&!booth->library.isVisible();
            booth->focused=0;
            booth->libraryButton.onClick();
            const bool toolbarReopensLibrary=libraryWasCollapsed&&booth->singleDeck&&booth->focused==2
                &&booth->library.target.getSelectedId()==3&&usableLibrary()&&booth->fx.isVisible()
                &&editingDeck.gridOpen&&booth->transportCommands==beforeBrowse;
            if(toolbarReopensLibrary){
                const auto shot=out.getSiblingFile(out.getFileNameWithoutExtension()+"-grid-library.png");
                FileOutputStream png(shot);
                PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);
            }
            booth->libraryButton.onClick();
            const bool toolbarClosesVisibleLibrary=!booth->libraryOpen&&!booth->library.isVisible()
                &&editingDeck.gridOpen&&booth->fx.isVisible();
            pass&=deckBrowseShowsLibrary&&toolbarReopensLibrary&&toolbarClosesVisibleLibrary;
            deck.wave.status.clear();
            deck.unload.onClick();
            const bool ejectRestoresDropHint=deck.wave.status==syzygy::Waveform::dropHint&&deck.metadata.getText().isEmpty();
            pass&=ejectRestoresDropHint;
            booth->decks[2].edit.onClick();
            booth->libraryOpen=true;
            booth->setSize(1000,600);
            booth->setSingleDeck(true);
            const auto commands=booth->transportCommands;
            booth->decks[0].playing=true;
            bool focusSwitchesAllDecks=true;
            for(int selection:{2,3,4,1}){
                booth->deckFocus.setSelectedId(selection,sendNotificationSync);
                focusSwitchesAllDecks&=booth->focused==selection-1&&booth->library.target.getSelectedId()==selection
                    &&booth->decks[0].playing&&booth->transportCommands==commands;
                for(int i=0;i<4;++i){
                    const bool selected=i==selection-1;
                    focusSwitchesAllDecks&=booth->decks[i].isVisible()==selected
                        &&booth->channels[i].isVisible()==selected&&booth->rate[i].isVisible()==selected
                        &&booth->mt[i].isVisible()==selected;
                }
            }
            booth->decks[0].playing=false;
            booth->deckFocus.setSelectedId(3,sendNotificationSync);
            const auto focusShot=out.getSiblingFile(out.getFileNameWithoutExtension()+"-laptop-focus.png");
            {FileOutputStream png(focusShot);PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);}
            booth->setSingleDeck(false);
            focusSwitchesAllDecks&=!booth->deckFocus.isVisible();
            booth->setSingleDeck(true);
            focusSwitchesAllDecks&=booth->deckFocus.getSelectedId()==3&&booth->decks[2].isVisible();
            const auto gridMidi="d2@cdj-3000x:screen/view=grid";
            const auto jogMidi="d2@cdj-3000x:jog";
            editingDeck.engineReady=true;
            booth->midiAction({gridMidi,"down",1});
            const auto initialOrigin=editingDeck.grid.value.origin;
            booth->midiAction({jogMidi,"rel",2});
            const auto editedOrigin=editingDeck.grid.value.origin;
            const bool visibleJogEditsGrid=editingDeck.gridOpen&&!editingDeck.jog.active()
                &&std::abs(editedOrigin-initialOrigin-.002)<1e-9;
            booth->deckFocus.setSelectedId(1,sendNotificationSync);
            booth->midiAction({jogMidi,"rel",2});
            const bool hiddenJogUsesTransport=!editingDeck.gridOpen&&!editingDeck.grid.isVisible()
                &&editingDeck.jog.external()&&editingDeck.grid.value.origin==editedOrigin;
            booth->midiAction({jogMidi,"up",0});
            booth->midiAction({gridMidi,"down",1});
            const bool midiFollowsOpenedGrid=editingDeck.gridOpen&&editingDeck.isVisible()&&editingDeck.grid.isVisible()
                &&booth->deckFocus.getSelectedId()==3&&booth->library.target.getSelectedId()==3&&!editingDeck.jog.active();
            editingDeck.engineReady=false;
            pass&=visibleJogEditsGrid&&hiddenJogUsesTransport&&midiFollowsOpenedGrid;
            const BorderSize<int> frame(32,8,8,8);
            const auto laptop=juce::Rectangle<int>(-1380,42,1280,678);
            const auto large=juce::Rectangle<int>(200,100,1920,1040);
            const auto fitted=fittedWindowBounds(laptop,frame,{1440,900});
            const auto regular=fittedWindowBounds(large,frame,{1440,900});
            const bool fitsWorkArea=laptop.contains(frame.addedTo(fitted))&&large.contains(frame.addedTo(regular))
                &&fitted.getWidth()==1264&&fitted.getHeight()==638&&regular.getWidth()==1440&&regular.getHeight()==900;
            const bool previewOffBooth=booth->render.getParentComponent()==nullptr;
            booth->showPerformance();
            auto* diagnostics=booth->performanceWindow->panel;
            const bool previewInDiagnostics=syzygy::EngineFileHost::sourceOnly
                ?booth->render.getParentComponent()==diagnostics&&booth->render.isShowing()
                    &&diagnostics->getLocalBounds().contains(booth->render.getBounds())
                    &&!booth->render.getBounds().isEmpty()&&static_cast<bool>(booth->render.onClick)
                :booth->render.getParentComponent()==nullptr;
            const auto offlineSummary=syzygy::PerformancePanel::formatSummary(diagnostics->report());
            const bool offlineReadings=offlineSummary.contains("Audio output: Off")&&offlineSummary.contains("Connection: Offline Solo")
                &&!offlineSummary.contains("Network RTT")&&!offlineSummary.contains("unavailable ms")
                &&!offlineSummary.contains("unavailable%")&&!offlineSummary.contains("unavailable paints/s");
            auto fixture=diagnostics->report();
            auto* readings=fixture.getDynamicObject();
            readings->setProperty("processes",syzygy::object({{"cpuPercentHostCapacity",0.0},{"gpuUtilizationPercent",0.0},{"privateCommittedBytes",2097152}}));
            auto* network=fixture["network"].getDynamicObject();
            network->setProperty("phase","joined");
            network->setProperty("peers",1);
            network->setProperty("transport","Native direct peer");
            network->setProperty("roundTripMs",syzygy::object({{"p50",4.0}}));
            auto* output=fixture["audio"].getDynamicObject();
            output->setProperty("running",true);
            output->setProperty("ready",true);
            output->setProperty("backend","Fixture output");
            output->setProperty("bufferDurationMs",10.0);
            const auto connectedSummary=syzygy::PerformancePanel::formatSummary(fixture);
            const bool numericReadings=connectedSummary.contains("CPU: 0.0% of host capacity")
                &&connectedSummary.contains("GPU (app engine): 0.0%")
                &&connectedSummary.contains("Private committed RAM: 2.0 MiB")
                &&connectedSummary.contains("Network RTT p50: 4.0 ms")
                &&connectedSummary.contains("Fixture output buffer: 10.0 ms")
                &&connectedSummary.contains("Clock jitter: unavailable");
            network->setProperty("phase","reconnecting");
            output->setProperty("ready",false);
            const auto reconnectSummary=syzygy::PerformancePanel::formatSummary(fixture);
            const bool recoveringReadings=reconnectSummary.contains("Connection: Reconnecting...")
                &&reconnectSummary.contains("Audio output: Opening...")
                &&!reconnectSummary.contains("4.0 ms")&&!reconnectSummary.contains("10.0 ms");
            const auto performanceImage=out.getSiblingFile(out.getFileNameWithoutExtension()+"-performance.png");
            {FileOutputStream png(performanceImage);PNGImageFormat().writeImageToStream(diagnostics->createComponentSnapshot(diagnostics->getLocalBounds()),png);}
            booth->performanceWindow->closeButtonPressed();
            pass&=focusSwitchesAllDecks&&fitsWorkArea&&previewOffBooth&&previewInDiagnostics
                &&offlineReadings&&numericReadings&&recoveringReadings;
            booth->closeGridEditorsExcept(-1);
            booth->libraryOpen=true;
            auto& browser=booth->library;
            browser.drives.addItem("Fixture library",1);
            browser.drives.setSelectedId(1,dontSendNotification);
            Array<var> libraryTracks;
            for(int track:{1,2,3,4})libraryTracks.add(syzygy::object({{"id",track},{"title","Fixture track "+String(track)},
                {"artist","Fixture artist"},{"bpm",120+track},{"key","6A"}}));
            browser.setCatalog(syzygy::object({{"tracks",libraryTracks},{"sourceKind","collection"}}));
            Array<var> libraryLayouts;
            for(const int width:{800,900,1024})for(const bool single:{true,false}){
                booth->setSize(width,650);
                booth->setSingleDeck(single);
                const std::array<Component*,8> controls{&browser.drives,&browser.playlists,&browser.refresh,
                    &browser.choose,&browser.file,&browser.search,&browser.target,&browser.load};
                const int resultHeight=browser.table.getHeight()-browser.table.getHeaderHeight();
                const int resultRows=single&&syzygy::UsbBrowser::narrowToolbar(browser.getWidth())?3:1;
                const int waveformHeight=booth->decks[static_cast<size_t>(booth->focused)].wave.getHeight();
                bool usable=browser.isVisible()&&browser.search.getWidth()>=180
                    &&resultHeight>=resultRows*browser.table.getRowHeight()&&waveformHeight>=(single?100:20);
                for(size_t i=0;i<controls.size();++i){
                    const auto bounds=controls[i]->getBounds();
                    usable&=browser.getLocalBounds().contains(bounds)&&bounds.getWidth()>=40
                        &&bounds.getHeight()>=20&&!bounds.intersects(browser.table.getBounds());
                    for(size_t j=i+1;j<controls.size();++j)usable&=!bounds.intersects(controls[j]->getBounds());
                }
                libraryLayouts.add(syzygy::object({{"width",width},{"singleDeck",single},{"pass",usable},
                    {"searchWidth",browser.search.getWidth()},{"resultHeight",resultHeight},{"waveformHeight",waveformHeight}}));
                pass&=usable;
                if(width==800&&single){
                    const auto shot=out.getSiblingFile(out.getFileNameWithoutExtension()+"-narrow-library.png");
                    FileOutputStream png(shot);
                    PNGImageFormat().writeImageToStream(browser.createComponentSnapshot(browser.getLocalBounds()),png);
                }
            }
            booth->libraryOpen=false;
            booth->fxOpen=false;
            booth->fx.setVisible(false);
            for(auto& d:booth->decks){d.gridOpen=false;d.grid.setVisible(false);}
            booth->setSize(1200,720);
            booth->focusDeck(0);
            booth->setDeckView(2);
            const auto pairVisible=[booth](size_t first){
                for(size_t i=0;i<booth->decks.size();++i){
                    const bool shown=i==first||i==first+1;
                    if(booth->decks[i].isVisible()!=shown||booth->channels[i].isVisible()!=shown)return false;
                    if(shown&&(booth->decks[i].wave.getHeight()<220||booth->decks[i].play.getHeight()<36))return false;
                }
                return booth->deckPair.isVisible()&&!booth->deckFocus.isVisible();
            };
            const bool pairAB=pairVisible(0);
            const auto pairImage=out.getSiblingFile("two-deck-booth.png");
            {
                FileOutputStream png(pairImage);
                PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);
            }
            booth->deckPair.setSelectedId(2,sendNotificationSync);
            const bool pairCD=pairVisible(2);
            booth->applyViewCommand(1);
            const bool pairToSingle=booth->singleDeck&&booth->focused==2&&booth->decks[2].isVisible()&&!booth->deckPair.isVisible();
            booth->applyViewCommand(4);
            const bool pairToFour=!booth->singleDeck&&!booth->pairDecks&&std::all_of(booth->decks.begin(),booth->decks.end(),[](const Deck& d){return d.isVisible();});
            const bool pairLayout=pairAB&&pairCD&&pairToSingle&&pairToFour&&pairImage.getSize()>0;
            const auto defaultSpan=deck.wave.visibleSeconds();
            deck.zoomIn.onClick();
            const auto zoomed=deck.wave.visibleSeconds();
            for(int i=0;i<20;++i)deck.zoomIn.onClick();
            const auto minimum=deck.wave.visibleSeconds();
            for(int i=0;i<20;++i)deck.zoomOut.onClick();
            const bool visibleZoom=defaultSpan==8.&&zoomed<defaultSpan&&minimum==2.
                &&deck.wave.visibleSeconds()==32.&&deck.overview.visibleSeconds()==deck.overview.duration
                &&!deck.overview.getBounds().intersects(deck.zoomIn.getBounds());
            booth->applyViewCommand(53);
            const bool zoomHidden=!deck.zoomIn.isVisible()&&!deck.zoomOut.isVisible()&&!deck.zoomLabel.isVisible();
            const auto wheelTime=Time::getCurrentTime();
            const MouseEvent wheelEvent(Desktop::getInstance().getMainMouseSource(),{},ModifierKeys{},
                0,0,0,0,0,&deck.overview,&deck.overview,wheelTime,{},wheelTime,0,false);
            MouseWheelDetails wheel{};
            wheel.deltaY=1.f;
            deck.overview.mouseWheelMove(wheelEvent,wheel);
            const bool waveformZoom=visibleZoom&&zoomHidden&&deck.wave.visibleSeconds()<32.;
            deck.zoomOut.onClick();
            const auto fullWaveHeight=deck.wave.getHeight();
            booth->applyViewCommand(12);
            const bool controllerLayout=deck.metadata.isVisible()&&!deck.play.isVisible()&&!deck.deckPanel.isVisible()
                &&!booth->rate[0].isVisible()&&deck.overview.getBottom()<=deck.wave.getY()
                &&deck.wave.getHeight()>fullWaveHeight;
            {
                FileOutputStream png(out.getSiblingFile("controller-booth.png"));
                PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);
            }
            booth->applyViewCommand(11);
            const bool compactLayout=!deck.metadata.isVisible()&&deck.play.isVisible()
                &&!deck.deckPanel.isVisible()&&booth->rate[0].isVisible();
            booth->applyViewCommand(22);
            booth->applyViewCommand(31);
            const bool customLayout=deck.deckPanel.isVisible()&&booth->skin.accent==Colour(0xff70bdff);
            const auto preferenceFile=syzygy::boothViewPreferencesFile();
            const auto saved=booth->viewPreferences;
            const auto saveDeadline=Time::getMillisecondCounterHiRes()+2000;
            while(syzygy::readBoothView(preferenceFile)!=saved&&Time::getMillisecondCounterHiRes()<saveDeadline)
                Thread::sleep(10);
            const bool viewSaved=!saved.zoomButtons&&syzygy::readBoothView(preferenceFile)==saved;
            booth->applyViewCommand(40);
            const bool viewReset=booth->viewPreferences==syzygy::BoothViewPreferences{}
                &&!deck.metadata.isVisible()&&deck.play.isVisible()&&!deck.deckPanel.isVisible()
                &&booth->rate[0].isVisible()&&deck.overview.getY()>=deck.wave.getBottom();
            const bool viewOptions=defaultCompact&&controllerLayout&&compactLayout&&customLayout&&viewSaved&&viewReset;
            booth->applyViewCommand(4);
            const auto accent=booth->skin.accent;
            const bool globalFxColour=booth->fx.time.findColour(Slider::rotarySliderFillColourId)==accent
                &&booth->fx.color.parameter.findColour(Slider::rotarySliderFillColourId)==accent;
            booth->fx.applyControl("fx.assign",8);
            const bool deckFxColour=booth->fx.depth.findColour(Slider::rotarySliderFillColourId)==syzygy::mixerChannelColour(3);
            booth->fx.applyControl("fx.assign",16);
            const bool fxColours=globalFxColour&&deckFxColour;
            Deck freshLoopDeck;
            prepareMidiLoopDeck(freshLoopDeck);
            const bool fourBeatReady=freshLoopDeck.loopA.isEnabled()&&!freshLoopDeck.loop.isEnabled();
            freshLoopDeck.loop.onClick();
            const bool emptyReloop=!freshLoopDeck.wave.loopActive;
            freshLoopDeck.quantize.setToggleState(false,dontSendNotification);
            freshLoopDeck.setPosition(4.);
            if(freshLoopDeck.loopA.isEnabled())freshLoopDeck.loopA.onClick();
            const bool firstLoop=emptyReloop&&freshLoopDeck.wave.loopActive&&freshLoopDeck.wave.loopEnd==6.;
            freshLoopDeck.loop.onClick();
            freshLoopDeck.loop.onClick();
            const bool freshLoopControls=fourBeatReady&&firstLoop&&freshLoopDeck.wave.loopActive
                &&freshLoopDeck.wave.loopStart==4.&&freshLoopDeck.wave.loopEnd==6.;
            prepareMidiLoopDeck(deck);
            deck.quantize.setToggleState(false,dontSendNotification);
            deck.setPosition(4.);
            deck.loopA.onClick();
            const bool fourBeat=deck.wave.loopActive&&deck.wave.loopStart==4.&&deck.wave.loopEnd==6.
                &&deck.loopA.getButtonText()=="1/2"&&deck.loopB.isEnabled();
            deck.loopA.onClick();
            const bool halved=deck.wave.loopEnd==5.;
            deck.loopB.onClick();
            const bool doubled=deck.wave.loopEnd==6.;
            deck.loop.onClick();
            const bool exited=!deck.wave.loopActive&&deck.loop.getButtonText()=="RELOOP";
            deck.loop.onClick();
            const bool recalled=deck.wave.loopActive&&deck.wave.loopEnd==6.;
            deck.loop.onClick();
            const bool loopControls=fourBeat&&halved&&doubled&&exited&&recalled
                &&deck.loopA.getButtonText()=="4 BEAT"&&!deck.loopB.isEnabled();
            std::vector<unsigned char> signal(27000);
            for(size_t i=0;i<booth->decks.size();++i){
                auto& d=booth->decks[i];
                if(i>0)prepareMidiLoopDeck(d);
                const std::array<const char*,4> keys{"C# minor","1A","7B","F#m"};
                d.track->key=keys[i];
                d.refreshMetadata();
                d.setPosition(10.+.125*static_cast<double>(i));
                for(size_t bin=0;bin<signal.size()/3;++bin){
                    const size_t phase=(bin+i*9)%75;
                    signal[3*bin]=static_cast<unsigned char>(phase<26?135-4*phase:15+bin%11);
                    signal[3*bin+1]=static_cast<unsigned char>(20+(bin*7+i*13)%40);
                    signal[3*bin+2]=static_cast<unsigned char>(phase%19<3?93:13+bin%23);
                }
                d.wave.setWaveData(signal,{},60.);
                d.overview.setWaveData(signal,{},60.);
            }
            deck.setPosition(17.2);
            const bool deckCountdown=deck.trackTime.getText()=="-0:43 / 1:00";
            deck.setPosition(60.);
            const bool trackDetails=deckCountdown&&deck.trackTime.getText()=="-0:00 / 1:00"
                &&deck.trackKey.getText()=="12A"&&deck.trackTempo.getText()=="120.00 BPM"
                &&deck.trackKey.getRight()<=deck.syncButton.getX();
            deck.setPosition(10.);
            const auto originalZoom=deck.wave.visibleSeconds();
            booth->applyViewCommand(51);
            const bool horizontalStack=booth->waveformStack.isVisible()
                &&std::all_of(booth->decks.begin(),booth->decks.end(),[booth](const Deck& d){
                    return d.wave.getParentComponent()==&booth->waveformStack&&d.wave.isVisible()&&!d.wave.isTransformed();
                });
            {
                FileOutputStream png(out.getSiblingFile("stacked-horizontal.png"));
                PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);
            }
            Array<var> keyTracks{
                syzygy::object({{"id",1},{"title","Same key"},{"key","Dbm"},{"bpm",120}}),
                syzygy::object({{"id",2},{"title","Adjacent key across 12 and 1"},{"key","1A"},{"bpm",121}}),
                syzygy::object({{"id",3},{"title","Relative major"},{"key","E Major"},{"bpm",122}}),
                syzygy::object({{"id",4},{"title","Different key"},{"key","2B"},{"bpm",123}}),
                syzygy::object({{"id",5},{"title","Unknown key"},{"key","13A"},{"bpm",124}})
            };
            booth->library.setCatalog(syzygy::object({{"tracks",keyTracks}}));
            booth->library.target.setSelectedId(2,dontSendNotification);
            deck.playing=true;
            booth->refreshLibraryKey();
            using KeyMatch=syzygy::KeyMatch;
            const bool libraryKeys=booth->library.table.getHeader().getColumnName(4)=="KEY / A"
                &&booth->library.keyMatchAt(0)==KeyMatch::exact&&booth->library.keyMatchAt(1)==KeyMatch::compatible
                &&booth->library.keyMatchAt(2)==KeyMatch::compatible&&booth->library.keyMatchAt(3)==KeyMatch::none
                &&!booth->library.keyAt(4)&&booth->library.getCellTooltip(2,4).contains("Deck A (12A)");
            booth->libraryOpen=true;
            booth->resized();
            {
                FileOutputStream png(out.getSiblingFile("deck-details-and-keys.png"));
                PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);
            }

            using Theme=syzygy::ThemeRole;
            const auto themeIndex=[](Theme role){return static_cast<size_t>(role);};
            const auto settings=booth->settingsMenu();
            std::array<bool,8> settingsEntries{};
            PopupMenu::MenuItemIterator items(settings);
            while(items.next()){
                const auto& item=items.getItem();
                if(item.itemID>0&&item.itemID<=static_cast<int>(settingsEntries.size()))
                    settingsEntries[static_cast<size_t>(item.itemID-1)]=item.image!=nullptr&&item.isEnabled;
            }
            bool appearanceSettings=booth->settingsButton.isVisible()
                &&std::all_of(settingsEntries.begin(),settingsEntries.end(),[](bool found){return found;});
            for(auto glyph:{static_cast<int>(Skin::settingsSymbol),0xe51c,0xe518,0xe40a,0xe050,0xe312,0xe7ef,
                    static_cast<int>(Skin::recordSymbol),0xe639,0xe9e4}){
                appearanceSettings&=symbols&&static_cast<bool>(symbols->getNominalGlyphForCodepoint(static_cast<juce_wchar>(glyph)));
            }
            booth->openSetting(1);
            appearanceSettings&=booth->appearance.light
                &&syzygy::themeColour(*booth,Theme::panel).getPerceivedBrightness()>.8f
                &&syzygy::themeColour(deck.wave,Theme::waveform).getPerceivedBrightness()>.8f;
            {
                FileOutputStream png(out.getSiblingFile("light-booth.png"));
                PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);
            }
            booth->openSetting(2);
            auto& appearancePanel=*booth->appearanceWindow->panel;
            appearanceSettings&=appearancePanel.light.getToggleState();
            const auto testTint=Colour::fromRGB(44,84,138);
            appearancePanel.role.setSelectedId(static_cast<int>(Theme::deckA)+1,dontSendNotification);
            appearancePanel.editColour(Theme::deckA,testTint);
            appearanceSettings&=deck.badge.findColour(Label::textColourId)==testTint
                &&booth->channels[0].low.findColour(Slider::rotarySliderFillColourId)==testTint;
            const auto appearanceFile=out.getSiblingFile("appearance-round-trip.json");
            syzygy::saveBoothAppearance(appearanceFile,booth->appearance);
            const auto roundTrip=syzygy::readBoothAppearance(appearanceFile);
            appearanceSettings&=roundTrip.light&&roundTrip.active()[themeIndex(Theme::deckA)]==testTint.getARGB()
                &&roundTrip.overrides[0][themeIndex(Theme::deckA)]==0;
            {
                FileOutputStream png(out.getSiblingFile("light-appearance.png"));
                PNGImageFormat().writeImageToStream(appearancePanel.createComponentSnapshot(appearancePanel.getLocalBounds()),png);
            }
            appearancePanel.resetColour.onClick();
            appearanceSettings&=deck.badge.findColour(Label::textColourId)!=testTint;
            appearancePanel.dark.onClick();
            appearanceSettings&=!booth->appearance.light
                &&syzygy::themeColour(*booth,Theme::panel).getPerceivedBrightness()<.2f;
            {
                FileOutputStream boothPng(out.getSiblingFile("dark-booth.png"));
                PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),boothPng);
                FileOutputStream png(out.getSiblingFile("dark-appearance.png"));
                PNGImageFormat().writeImageToStream(appearancePanel.createComponentSnapshot(appearancePanel.getLocalBounds()),png);
            }
            const auto originalAppearance=booth->appearance;
            const int originalAccent=booth->viewPreferences.accent;
            const auto themePath=out.getSiblingFile("round-trip.openbooththeme");
            bool themesPass=appearancePanel.themes.getNumItems()>=9;
            for(size_t i=0;i<syzygy::themePresets.size();++i){
                appearancePanel.themes.setSelectedId(static_cast<int>(i)+1,dontSendNotification);
                appearancePanel.themes.onChange();
                const auto preset=syzygy::makeThemePreset(i);
                themesPass&=booth->appearance.light==preset.appearance.light
                    &&booth->appearance.overrides==preset.appearance.overrides;
            }
            appearancePanel.themes.setSelectedId(4,dontSendNotification);
            appearancePanel.themes.onChange();
            appearancePanel.name.setText("Booth fixture",false);
            appearancePanel.save.onClick();
            const auto savedThemes=syzygy::loadSavedThemes();
            themesPass&=savedThemes.size()==1&&savedThemes.front().name=="Booth fixture"
                &&appearancePanel.themes.getNumItems()==static_cast<int>(syzygy::themePresets.size()+1);
            const auto deckColourBefore=syzygy::themeColour(*booth,Theme::deckA);
            const auto previousWaveMid=syzygy::themeColour(*booth,Theme::waveMid);
            const auto lightPaletteBefore=booth->appearance.overrides[1];
            appearancePanel.waveforms.setSelectedId(3,dontSendNotification);
            appearancePanel.waveforms.onChange();
            themesPass&=syzygy::themeColour(*booth,Theme::waveMid)!=previousWaveMid
                &&syzygy::themeColour(*booth,Theme::deckA)==deckColourBefore
                &&!syzygy::themeColour(*booth,Theme::importedWaveTint).isTransparent()
                &&booth->appearance.overrides[1]==lightPaletteBefore;
            const auto sharedTheme=booth->currentTheme("Booth fixture");
            syzygy::writeTheme(themePath,sharedTheme);
            const auto importedTheme=syzygy::readTheme(themePath);
            themesPass&=importedTheme.name==sharedTheme.name
                &&importedTheme.appearance.light==sharedTheme.appearance.light
                &&importedTheme.appearance.overrides==sharedTheme.appearance.overrides;
            booth->applyNamedTheme(importedTheme);
            themesPass&=booth->appearance.overrides==sharedTheme.appearance.overrides;
            appearancePanel.waveforms.setSelectedId(1,dontSendNotification);
            appearancePanel.waveforms.onChange();
            themesPass&=syzygy::themeColour(*booth,Theme::waveMid)==previousWaveMid
                &&syzygy::themeColour(*booth,Theme::importedWaveTint).isTransparent();
            booth->applyNamedTheme(importedTheme);
            // Show every palette against the same track data and layout.
            booth->setSize(1440,900);
            booth->libraryOpen=true;
            booth->resized();
            const auto gallery=out.getSiblingFile("gallery");
            gallery.createDirectory();
            const auto captureGallery=[&](const String& prefix,const String& name){
                const auto filename=prefix+name.toLowerCase().replaceCharacter(' ','-')+".png";
                FileOutputStream png(gallery.getChildFile(filename));
                return PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);
            };
            for(size_t i=0;i<syzygy::themePresets.size();++i){
                const auto preset=syzygy::makeThemePreset(i);
                booth->applyNamedTheme(preset);
                themesPass&=captureGallery("theme-",preset.name);
            }
            std::vector<unsigned char> rgbFixture;
            rgbFixture.reserve(signal.size()*2/3);
            for(size_t i=0;i<signal.size()/3;++i){
                const int n=static_cast<int>(i%180);
                const int red=(n/24)%8,green=(n/14)%8,blue=(n/9)%8;
                const unsigned word=(red<<13)|(green<<10)|(blue<<7)|((3+n%26)<<2);
                rgbFixture.push_back(static_cast<unsigned char>(word>>8));
                rgbFixture.push_back(static_cast<unsigned char>(word));
            }
            for(auto& item:booth->decks){
                item.wave.setWaveData(signal,rgbFixture,60);
                item.overview.setWaveData(signal,rgbFixture,60);
            }
            booth->applyNamedTheme(syzygy::makeThemePreset(0));
            for(size_t i=0;i<syzygy::waveformPresets.size();++i){
                const auto& preset=syzygy::waveformPresets[i];
                syzygy::applyWaveformPreset(booth->appearance,i);
                booth->applyAppearance();
                themesPass&=deck.wave.usesImportedRgb()==preset.preferImportedRgb
                    &&deck.overview.usesImportedRgb()==preset.preferImportedRgb
                    &&captureGallery("wave-",preset.name);
            }
            auto exportedRgb=booth->currentTheme("RGB release fixture");
            syzygy::applyWaveformPreset(exportedRgb.appearance,6);
            syzygy::writeTheme(themePath,exportedRgb);
            themesPass&=syzygy::readTheme(themePath).appearance.preferImportedRgb[0];
            booth->applyNamedTheme(importedTheme);
            const auto invalidTheme=out.getSiblingFile("invalid.openbooththeme");
            invalidTheme.replaceWithText("{\"format\":\"openbooth-theme\",\"version\":2}");
            bool invalidRejected=false;
            try{syzygy::readTheme(invalidTheme);}catch(const std::exception&){invalidRejected=true;}
            themesPass&=invalidRejected&&booth->appearance.overrides==sharedTheme.appearance.overrides;
            {
                FileOutputStream png(out.getSiblingFile("copper-theme.png"));
                PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);
                FileOutputStream editor(out.getSiblingFile("theme-library.png"));
                PNGImageFormat().writeImageToStream(appearancePanel.createComponentSnapshot(appearancePanel.getLocalBounds()),editor);
            }
            booth->appearance=originalAppearance;
            booth->viewPreferences.accent=originalAccent;
            booth->appearanceChanged();
            booth->appearanceWindow->closeButtonPressed();
            pass&=appearanceSettings&&themesPass;
            deck.playing=false;
            booth->libraryOpen=false;
            booth->refreshLibraryKey();
            booth->applyViewCommand(52);
            bool verticalStack=true;
            for(size_t i=0;i<booth->decks.size();++i){
                auto& d=booth->decks[i];
                const auto actual=booth->getLocalArea(&d.wave,d.wave.getLocalBounds());
                verticalStack&=d.wave.isTransformed()&&actual.getWidth()<actual.getHeight()
                    &&booth->waveformStack.getBounds().contains(actual)
                    &&!actual.intersects(booth->channels[i].getBounds());
            }
            {
                FileOutputStream png(out.getSiblingFile("stacked-vertical.png"));
                PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),png);
            }
            booth->applyViewCommand(2);
            booth->focusDeck(2);
            booth->resized();
            const bool pairStack=!booth->decks[0].wave.isVisible()&&booth->decks[2].wave.isVisible();
            booth->applyViewCommand(50);
            const bool returned=!booth->waveformStack.isVisible()&&deck.wave.getParentComponent()==&deck
                &&!deck.wave.isTransformed()&&deck.wave.visibleSeconds()==originalZoom&&deck.wave.bandBytes()==signal.size();
            const bool waveformLayouts=horizontalStack&&verticalStack&&pairStack&&returned;
            const bool mixerUnity=booth->master.getValue()==1.&&std::all_of(booth->channels.begin(),booth->channels.end(),
                [](const auto& channel){return channel.fader.getValue()==1.&&channel.cue.getBottom()<=channel.name.getY()
                    &&channel.low.getX()<channel.mid.getX()&&channel.mid.getX()<channel.hi.getX();});
            pass&=pairLayout&&waveformZoom&&viewOptions&&waveformLayouts&&loopControls&&freshLoopControls&&mixerUnity&&fxColours&&trackDetails&&libraryKeys;
            syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"audioDeviceOpened",false},{"pairLayout",pairLayout},{"defaultCompact",defaultCompact},{"fxColours",fxColours},{"appearanceSettings",appearanceSettings},{"themes",themesPass},{"waveformLayouts",waveformLayouts},{"horizontalStack",horizontalStack},{"verticalStack",verticalStack},{"pairStack",pairStack},{"stackReturned",returned},{"loopControls",loopControls},{"freshLoopControls",freshLoopControls},{"fourBeatReady",fourBeatReady},{"emptyReloop",emptyReloop},{"fourBeat",fourBeat},{"halved",halved},{"doubled",doubled},{"exited",exited},{"recalled",recalled},{"mixerUnity",mixerUnity},{"viewOptions",viewOptions},{"viewSaved",viewSaved},{"trackDetails",trackDetails},{"libraryKeys",libraryKeys},{"controllerLayout",controllerLayout},{"compactLayout",compactLayout},{"customLayout",customLayout},{"viewReset",viewReset},{"waveformZoom",waveformZoom},{"pairAB",pairAB},{"pairCD",pairCD},{"pairToSingle",pairToSingle},{"pairToFour",pairToFour},{"rows",rows},{"libraryLayouts",libraryLayouts},{"uiTypeface",uiFont},{"titleTypeface",titleFont},{"titleStyle",titleFace->getStyle()},{"transportSymbols",transportSymbols},{"gridRowFollowsDeck",gridRowFollowsDeck},{"ejectRestoresDropHint",ejectRestoresDropHint},{"focusSwitchesAllDecks",focusSwitchesAllDecks},{"fitsWorkArea",fitsWorkArea},{"deckBrowseShowsLibrary",deckBrowseShowsLibrary},{"toolbarReopensLibrary",toolbarReopensLibrary},{"toolbarClosesVisibleLibrary",toolbarClosesVisibleLibrary},{"visibleJogEditsGrid",visibleJogEditsGrid},{"hiddenJogUsesTransport",hiddenJogUsesTransport},{"midiFollowsOpenedGrid",midiFollowsOpenedGrid},{"deckPreviewOffBooth",previewOffBooth},{"deckPreviewInPerformance",previewInDiagnostics},
                {"performanceReadings",syzygy::object({{"offline",offlineReadings},{"measured",numericReadings},{"reconnecting",recoveringReadings}})}}));
            if(!pass)setApplicationReturnValue(1);quit();return;
        }
        if(args.size()==2&&args[0]=="--library-drag-test"){
            auto* booth=static_cast<Booth*>(window->getContentComponent());auto& library=booth->library;const File output(args[1]);
            library.roots={booth->tempRoot};library.drives.addItem("TEST USB",1);library.drives.setSelectedId(1,dontSendNotification);
            Array<var> tracks{syzygy::object({{"id",11},{"title","Alpha"},{"contentId","alpha"}}),syzygy::object({{"id",22},{"title","Beta"},{"contentId","beta"}})};
            Array<var> lists{syzygy::object({{"id",9},{"name","Beta only"},{"contentId","beta-list"}})};
            Array<var> entries{syzygy::object({{"playlistId",9},{"trackId",22},{"entryIndex",0}})};
            const auto catalogue=syzygy::object({{"tracks",tracks},{"playlists",lists},{"entries",entries}});
            library.setCatalog(catalogue);
            library.target.setSelectedId(4,dontSendNotification);
            std::vector<int> loads;
            const auto realLoad=library.loadRequested;
            library.loadRequested=[&](File root,int id,int deck,String) {
                loads.push_back(root==booth->tempRoot&&deck==3?id:-1);
            };
            library.table.selectRow(1);
            const bool returnHandled=static_cast<ListBox&>(library.table).keyPressed(KeyPress(KeyPress::returnKey));
            const bool keyboardLoadsSelectedTrack=returnHandled&&loads==std::vector<int>{22};
            loads.clear();
            library.search.setText("Beta",false);library.filter();library.loadSelected();
            const bool searchKeepsSelectedTrack=library.table.getSelectedRow()==0&&loads==std::vector<int>{22};
            SparseSet<int> selected;selected.addRange({0,1});const auto payload=library.getDragSourceDescription(selected);
            library.table.selectRow(0);
            library.search.setText("Alpha",false);library.filter(); // Original drag must still be Beta.
            loads.clear();library.loadSelected();
            const bool searchClearsHiddenTrack=library.table.getSelectedRow()==-1&&loads.empty();
            loads.clear();library.search.setText({},false);library.filter();library.table.selectRow(1);
            library.playlists.setSelectedId(2,dontSendNotification);library.filter();library.loadSelected();
            const bool playlistKeepsSelectedTrack=library.table.getSelectedRow()==0&&loads==std::vector<int>{22};
            library.playlists.setSelectedId(1,dontSendNotification);library.filter();
            library.table.selectRow(0);loads.clear();
            library.playlists.setSelectedId(2,dontSendNotification);library.filter();library.loadSelected();
            const bool playlistClearsHiddenTrack=library.table.getSelectedRow()==-1&&loads.empty();
            loads.clear();library.playlists.setSelectedId(1,dontSendNotification);library.filter();library.table.selectRow(1);
            library.setCatalog(catalogue,true);library.loadSelected();
            const bool refreshKeepsSelectedTrack=library.table.getSelectedRow()==1&&loads==std::vector<int>{22};
            loads.clear();library.setCatalog(syzygy::object({{"tracks",tracks}}));library.loadSelected();
            const bool catalogSwitchClearsSelection=library.table.getSelectedRow()==-1&&loads.empty();
            const auto otherRoot=booth->tempRoot.getChildFile("second-export");
            library.roots.push_back(otherRoot);
            library.drives.addItem("SECOND USB",2);
            library.table.selectRow(0);
            // ComboBox changes its selection before delivering onChange.
            library.drives.setSelectedId(2,sendNotificationAsync);
            library.loadSelected();
            const bool staleSourceLoadBlocked=loads.empty();
            const bool staleSourceDragBlocked=library.getDragSourceDescription(selected).isVoid();
            library.setCatalog(syzygy::object({{"tracks",tracks}}));
            library.table.selectRow(0);
            bool newSourceLoads=false;
            library.loadRequested=[&](File root,int id,int deck,String){
                newSourceLoads=root==otherRoot&&id==11&&deck==3;
            };
            library.loadSelected();
            const auto newPayload=library.getDragSourceDescription(selected);
            const bool newSourceDragValid=syzygy::isUsbTrackDrag(newPayload)&&newPayload["root"].toString()==otherRoot.getFullPathName();
            library.loadRequested=realLoad;
            bool routed=true,highlight=true;int calls=0;
            for(size_t i=0;i<4;++i){auto& d=booth->decks[i];const auto real=d.onUsbDrop;
                d.onUsbDrop=[&,i](File root,int id,String){++calls;routed&=root==booth->tempRoot&&id==22&& &d==&booth->decks[i];};
                const DragAndDropTarget::SourceDetails details(payload,&library.table,{20,20});
                routed&=d.isInterestedInDragSource(details);d.itemDragEnter(details);highlight&=d.trackDragOver;d.itemDragExit(details);highlight&=!d.trackDragOver;
                d.itemDragEnter(details);d.itemDropped(details);highlight&=!d.trackDragOver;d.onUsbDrop=real;
            }
            auto& d=booth->decks[0];const auto generation=d.generation;d.playing=true;
            d.itemDropped({payload,&library.table,{20,20}});const bool protectedDeck=d.generation==generation&&booth->status.getText().startsWith("Pause this deck");d.playing=false;
            const bool invalid=!d.isInterestedInDragSource({"unrelated",&library.table,{}})&&library.getDragSourceDescription({}).isVoid();
            syzygy::MidiRouter libraryMidi;
            syzygy::MidiBinding stepBinding,loadBinding,browseBinding;
            stepBinding.target="midi:library.step";stepBinding.source={1,0,30,0};
            stepBinding.mode="relative-2c";stepBinding.sensitivity=.5;
            loadBinding.target="midi:library.load";loadBinding.source={0,0,31,0};
            browseBinding.target="midi:d0.browse";browseBinding.source={0,0,32,0};
            libraryMidi.bind(stepBinding);libraryMidi.bind(loadBinding);libraryMidi.bind(browseBinding);
            libraryMidi.emit=[booth](const auto& event){booth->midiAction(event);};
            libraryMidi.layered=true;libraryMidi.layers={2,3};
            libraryMidi.accept({0,0,32,127});libraryMidi.accept({0,0,32,0});
            const bool midiBrowseFollowsBank=library.isVisible()&&library.target.getSelectedId()==3;
            library.loadRequested=[&](File root,int id,int deck,String contentId){
                loads.push_back(root==otherRoot&&deck==2&&contentId==(id==11?"alpha":"beta")?id:-1);
            };
            loads.clear();
            library.table.selectRow(0);
            libraryMidi.accept({1,0,30,1});
            const bool fractionalStepWaits=library.table.getSelectedRow()==0;
            libraryMidi.accept({1,0,30,1});
            libraryMidi.accept({1,0,30,2});
            const bool midiStepsAndClamps=fractionalStepWaits&&library.table.getSelectedRow()==1;
            libraryMidi.accept({0,0,31,127});libraryMidi.accept({0,0,31,127});libraryMidi.accept({0,0,31,0});
            const bool midiLoadsOnce=loads==std::vector<int>{22};
            libraryMidi.accept({1,0,30,126});
            const bool midiStepsBack=library.table.getSelectedRow()==0;
            library.search.setText("Beta",false);library.filter();
            libraryMidi.accept({0,0,31,127});libraryMidi.accept({0,0,31,0});
            const bool midiCannotLoadFilteredOut=loads==std::vector<int>{22}&&library.table.getSelectedRow()==-1;
            libraryMidi.accept({1,0,30,2});
            const bool midiStartsAtFirstResult=library.table.getSelectedRow()==0;
            library.drives.setSelectedId(1,dontSendNotification);
            static_cast<ListBox&>(library.table).keyPressed(KeyPress(KeyPress::returnKey));
            libraryMidi.accept({0,0,31,127});libraryMidi.accept({0,0,31,0});
            const bool keyboardAndMidiRejectStaleSource=loads==std::vector<int>{22};
            library.drives.setSelectedId(2,dontSendNotification);
            booth->libraryButton.onClick();
            libraryMidi.accept({0,0,31,127});libraryMidi.accept({0,0,31,0});
            const bool midiCannotLoadHidden=loads==std::vector<int>{22}&&!library.isVisible();
            library.loadRequested=realLoad;
            booth->showLibrary();
            auto& activeDeck=booth->decks[2];activeDeck.playing=true;
            const auto playbackGeneration=activeDeck.generation;
            libraryMidi.accept({0,0,31,127});libraryMidi.accept({0,0,31,0});
            const bool midiProtectsPlayingDeck=activeDeck.generation==playbackGeneration
                &&booth->status.getText().startsWith("Pause this deck");
            activeDeck.playing=false;
            booth->beginMidiPick(false);
            const auto toolbarPoint=booth->getLocalArea(&booth->libraryButton,booth->libraryButton.getLocalBounds()).getCentre();
            const auto tablePoint=booth->getLocalArea(&library.table,library.table.getLocalBounds()).getCentre();
            const auto loadPoint=booth->getLocalArea(&library.load,library.load.getLocalBounds()).getCentre();
            const auto highlighted=[&](Point<int> point,const String& target){
                booth->midiPicker.hoverAt(point);
                const auto entry=booth->midiPicker.hovered;
                return entry>=0&&booth->midiPicker.entries[static_cast<size_t>(entry)].target==target;
            };
            const bool pickerHighlightsLibrary=!booth->midiPicker.hitTest(toolbarPoint.x,toolbarPoint.y)
                &&highlighted(tablePoint,"midi:library.step")&&highlighted(loadPoint,"midi:library.load");
            const bool pass=routed&&calls==4&&highlight&&protectedDeck&&invalid&&static_cast<int>(payload["trackId"])==22
                &&searchKeepsSelectedTrack&&searchClearsHiddenTrack&&playlistKeepsSelectedTrack&&playlistClearsHiddenTrack
                &&refreshKeepsSelectedTrack&&catalogSwitchClearsSelection&&staleSourceLoadBlocked&&staleSourceDragBlocked
                &&newSourceLoads&&newSourceDragValid&&keyboardLoadsSelectedTrack&&midiBrowseFollowsBank
                &&midiStepsAndClamps&&midiLoadsOnce&&midiStepsBack&&midiCannotLoadFilteredOut&&midiStartsAtFirstResult
                &&keyboardAndMidiRejectStaleSource&&midiCannotLoadHidden&&midiProtectsPlayingDeck&&pickerHighlightsLibrary;
            syzygy::writeJson(output,syzygy::object({{"status",pass?"PASS":"FAIL"},{"audioDeviceOpened",false},{"scope","Native library selection, load and drag/drop component handlers"},
                {"filteredTrackIdentity",static_cast<int>(payload["trackId"])==22},{"allFourDeckTargets",routed&&calls==4},{"highlightCleared",highlight},
                {"keyboardLoadsSelectedTrack",keyboardLoadsSelectedTrack},
                {"midiBrowseFollowsBank",midiBrowseFollowsBank},{"midiStepsAndClamps",midiStepsAndClamps},
                {"midiLoadsOnce",midiLoadsOnce},{"midiStepsBack",midiStepsBack},{"midiCannotLoadFilteredOut",midiCannotLoadFilteredOut},
                {"midiStartsAtFirstResult",midiStartsAtFirstResult},{"keyboardAndMidiRejectStaleSource",keyboardAndMidiRejectStaleSource},
                {"midiCannotLoadHidden",midiCannotLoadHidden},{"midiProtectsPlayingDeck",midiProtectsPlayingDeck},
                {"pickerHighlightsLibrary",pickerHighlightsLibrary},
                {"searchKeepsSelectedTrack",searchKeepsSelectedTrack},{"searchClearsHiddenTrack",searchClearsHiddenTrack},
                {"playlistKeepsSelectedTrack",playlistKeepsSelectedTrack},{"playlistClearsHiddenTrack",playlistClearsHiddenTrack},
                {"refreshKeepsSelectedTrack",refreshKeepsSelectedTrack},{"catalogSwitchClearsSelection",catalogSwitchClearsSelection},
                {"staleSourceLoadBlocked",staleSourceLoadBlocked},{"staleSourceDragBlocked",staleSourceDragBlocked},
                {"newSourceLoads",newSourceLoads},{"newSourceDragValid",newSourceDragValid},
                {"playingDeckProtected",protectedDeck},{"invalidPayloadRejected",invalid}}));if(!pass)setApplicationReturnValue(1);quit();return;
        }
        if(args.size()==4&&(args[0]=="--usb-capture"||args[0]=="--usb-render")){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File output(args[1]),root(args[2]);const int id=args[3].getIntValue();
            probe=std::make_unique<EventLoopProbe>();booth->libraryOpen=true;booth->library.setVisible(true);booth->resized();
            booth->library.roots={root};booth->library.drives.addItem(root.getVolumeLabel()+" ("+root.getFullPathName()+")",1);booth->library.drives.setSelectedId(1,dontSendNotification);
            const bool renderAudio=args[0]=="--usb-render";
            booth->openUsb(root);booth->afterLoad=[this,booth,output,renderAudio]{
                auto& deck=booth->decks[0];if(!deck.track){setApplicationReturnValue(1);syzygy::writeJson(output.withFileExtension("json"),syzygy::object({{"error",deck.wave.status}}));quit();return;}
                deck.gridOpen=true;deck.grid.setVisible(true);deck.resized();deck.setPosition(std::min(60.,deck.wave.duration*.5));
                const auto before=deck.grid.value;deck.grid.earlier.onClick();const bool immediate=deck.wave.firstBeat==deck.grid.value.origin&&deck.grid.value.origin<before.origin;
                deck.grid.undo.onClick();const bool undone=deck.grid.value.origin==before.origin;deck.grid.bpm.setText(String(before.bpm+.1,6),false);deck.grid.bpm.onTextChange();
                const bool bpmLive=std::abs(deck.wave.bpm-(before.bpm+.1))<.00001;deck.grid.reset.onClick();
                bool playlistOrder=true,searchWorks=true;
                if(auto* entries=booth->library.catalog["entries"].getArray())if(!entries->isEmpty()){
                    const int id=(*entries)[0]["playlistId"];auto* lists=booth->library.catalog["playlists"].getArray();
                    if(lists)for(int i=0;i<lists->size();++i)if(static_cast<int>((*lists)[i]["id"])==id){booth->library.playlists.setSelectedId(i+2,dontSendNotification);booth->library.filter();break;}
                    std::vector<std::pair<int,int>> expected;for(const auto& e:*entries)if(static_cast<int>(e["playlistId"])==id)expected.emplace_back(static_cast<int>(e["entryIndex"]),static_cast<int>(e["trackId"]));std::sort(expected.begin(),expected.end());
                    auto* tracks=booth->library.catalog["tracks"].getArray();playlistOrder=booth->library.visible.size()==expected.size();
                    if(tracks&&playlistOrder)for(size_t i=0;i<expected.size();++i)playlistOrder&=static_cast<int>((*tracks)[booth->library.visible[i]]["id"])==expected[i].second;
                    const auto query=deck.track->title.substring(0,8);booth->library.playlists.setSelectedId(1,dontSendNotification);booth->library.search.setText(query,false);booth->library.filter();
                    size_t expectedCount=0;if(tracks)for(const auto& t:*tracks)if((t["title"].toString()+" "+t["artist"].toString()).containsIgnoreCase(query))++expectedCount;
                    searchWorks=expectedCount>0&&booth->library.visible.size()==expectedCount;
                    booth->library.search.setText("",false);booth->library.playlists.setSelectedId(1,dontSendNotification);booth->library.filter();}
                FileOutputStream pngFile(output);PNGImageFormat png;png.writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),pngFile);
                int cues=0;for(const auto& c:deck.wave.hotCues)if(c)++cues;
                const double savedBpm=deck.grid.value.bpm+.125;deck.grid.bpm.setText(String(savedBpm,6),false);deck.grid.bpm.onTextChange();
                syzygy::writeJson(output.withFileExtension("json"),syzygy::object({{"status",immediate&&undone&&bpmLive&&playlistOrder&&searchWorks?"PASS":"FAIL"},{"prepared",deck.track->prepared},
                    {"analysisWorkerInvoked",deck.track->analysisWorkerInvoked},{"analysisCacheHit",deck.track->analysisCacheHit},
                    {"key",deck.track->key},{"bandsSha256",deck.track->bands.empty()?String{}:SHA256(deck.track->bands.data(),deck.track->bands.size()).toHexString()},
                    {"bpm",deck.track->bpm},{"firstBeatSec",deck.track->firstBeat},{"bandBytes",static_cast<int>(deck.track->bands.size())},
                    {"hotCues",cues},{"tracks",booth->library.getNumRows()},{"gridImmediate",immediate},{"gridUndo",undone},{"gridBpmLive",bpmLive},{"playlistOrder",playlistOrder},{"searchWorks",searchWorks},
                    {"savedGridBpm",savedBpm},{"temporaryDirectory",booth->tempRoot.getFullPathName()},
                    {"audioDeviceOpened",false},{"messageLoop",probe->report()}}));
                if(!immediate||!undone||!bpmLive||!playlistOrder||!searchWorks)setApplicationReturnValue(1);
                if(renderAudio){booth->afterRender=[this,output](bool ok,File){auto report=syzygy::readJson(output.withFileExtension("json"));report.getDynamicObject()->setProperty("nativeFileRender",ok);syzygy::writeJson(output.withFileExtension("json"),report);if(!ok)setApplicationReturnValue(1);quit();};booth->renderProgramme(output.withFileExtension("f32"));}else quit();};
            // Exercise the actual library payload -> deck drop -> prepared
            // loader path, not a direct call to loadUsb from the test.
            const auto started=Time::getMillisecondCounterHiRes();testTimer=std::make_unique<CallbackTimer>();
            testTimer->action=[this,booth,id,started]{auto& library=booth->library;
                if(auto* tracks=library.catalog["tracks"].getArray())for(int row=0;row<library.getNumRows();++row)if(static_cast<int>((*tracks)[library.visible[static_cast<size_t>(row)]]["id"])==id){
                    SparseSet<int> selected;selected.addRange({row,row+1});const auto payload=library.getDragSourceDescription(selected);
                    testTimer->stopTimer();library.target.setSelectedId(4,dontSendNotification);booth->decks[0].itemDropped({payload,&library.table,{20,20}});return;}
                if(Time::getMillisecondCounterHiRes()-started>20000){testTimer->stopTimer();setApplicationReturnValue(1);quit();}};
            testTimer->startTimer(20);return;
        }
        if(args.isEmpty()){auto* booth=static_cast<Booth*>(window->getContentComponent());booth->scanOutputs(true);}
        if(args.size()==2 && args[0]=="--idle-probe") {
            const File out(args[1]);Timer::callAfterDelay(30000,[this,out]{
                syzygy::writeJson(out,syzygy::object({{"nativeJUCE",true},{"chromium",false},{"audioDeviceOpened",false}}));quit();});
        }
        if(args.size()==2 && args[0]=="--file-picker-test"){
        auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);
        auto finished=std::make_shared<std::atomic_bool>(false);
        auto finish=[this,booth,out,finished](const String& status){if(finished->exchange(true))return;const auto& track=booth->decks[0].track;Array<var> errors;if(!track)errors.add(booth->decks[0].wave.status);
            syzygy::writeJson(out,syzygy::object({{"status",status},{"loaded",track!=nullptr},{"source",track?track->source.getFullPathName():String{}},{"duration",track?track->duration:0.},{"sampleRate",track?track->sampleRate:0.},{"channels",track?track->channels:0},{"errors",errors}}));
            if(status!="PASS")setApplicationReturnValue(1);quit();};
        booth->afterLoad=[booth,finish]{finish(booth->decks[0].track?"PASS":"FAIL");};
        Timer::callAfterDelay(20000,[finish]{finish("FAIL");});
        Timer::callAfterDelay(1000,[booth]{booth->library.target.setSelectedId(1,dontSendNotification);booth->library.file.onClick();});return;
    }
    if(args.size()==6 && args[0]=="--m4a-reject-retry-test"){
        auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);
        auto index=std::make_shared<int>(0);auto rejections=std::make_shared<Array<var>>();
        auto rejectedPcm=std::make_shared<Array<var>>();auto rejectedPcmCount=std::make_shared<int>(-1);
        auto retried=std::make_shared<bool>(false);
        auto next=std::make_shared<std::function<void()>>();
        *next=[this,booth,out,index,rejections,rejectedPcm,rejectedPcmCount,retried,next,args]{
            if(*index<3){
                const auto slot=(*index)++;
                const File file(args[2+slot]);
                booth->load(0,file);
                return;
            }
            if(!*retried){
                Array<File> pcm;booth->tempRoot.findChildFiles(pcm,File::findFiles,true,"*.f32");
                *rejectedPcmCount=pcm.size();for(const auto& file:pcm)rejectedPcm->add(file.getFullPathName());
                if(*rejectedPcmCount!=0||booth->decks[0].track!=nullptr){
                    syzygy::writeJson(out,syzygy::object({{"status","FAIL"},{"stage","rejections"},{"loads",3},
                        {"loaded",booth->decks[0].track!=nullptr},{"pcmFiles",*rejectedPcm},{"pcmFileCount",*rejectedPcmCount},
                        {"rejections",*rejections}}));
                    setApplicationReturnValue(1);quit();return;
                }
                *retried=true;booth->load(0,File(args[5]));return;
            }
            const auto& retry=booth->decks[0];
            const bool pass=retry.track!=nullptr;
            syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"stage","retry"},{"loads",4},
                {"rejectedLoads",3},{"retryLoaded",pass},{"retryFrames",retry.track?retry.track->frames:0},
                {"retryDuration",retry.track?retry.track->duration:0.0},{"retrySampleRate",retry.track?retry.track->sampleRate:0.0},
                {"retryChannels",retry.track?retry.track->channels:0},{"pcmFiles",*rejectedPcm},{"pcmFileCount",*rejectedPcmCount},
                {"rejections",*rejections}}));
            if(!pass)setApplicationReturnValue(1);quit();
        };
        booth->afterLoad=[booth,index,rejections,retried,next]{
            if(!*retried&&*index<=3){
                Array<File> pcm;booth->tempRoot.findChildFiles(pcm,File::findFiles,true,"*.f32");
                rejections->add(syzygy::object({{"load",*index},{"loaded",booth->decks[0].track!=nullptr},
                    {"pcmFileCount",pcm.size()},
                    {"message",booth->decks[0].analysisError.isEmpty()?booth->decks[0].wave.status:booth->decks[0].analysisError}}));
            }
            (*next)();
        };
        (*next)();
        return;
    }
    if(args.size()==2 && args[0]=="--room-m4a-guard-test"){
        auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(args[1]);
        const auto m4a=File::getSpecialLocation(File::tempDirectory).getChildFile("room-guard-local.m4a");
        Array<var> checks;bool pass=true;
        const auto record=[&](const String& name,bool ok,var detail={}){
            checks.add(syzygy::object({{"name",name},{"pass",ok},{"detail",detail}}));pass&=ok;};

        // A playing local M4A blocks Host and Join before session state changes.
        auto local=std::make_shared<Track>();local->source=m4a;local->title="Local M4A";local->duration=2.0;
        local->frames=96000;local->sampleRate=48000;local->channels=2;
        local->identity=String::repeatedString(String::charToString('m'),64);
        booth->decks[0].track=local;booth->decks[0].loadSource=File{};booth->decks[0].playing=true;
        const auto epoch=booth->sharedEpoch;
        for(const auto* mode:{"host","join"}){
            const bool accepted=booth->enterRoom(syzygy::object({{"name","Guard"},{"service","offline"},
                {"room","LOCAL"},{"mode",String(mode)}}));
            record(String("playing-")+mode,!accepted&&booth->status.getText().contains("Pause decks")
                &&booth->decks[0].track==local&&booth->sharedEpoch==epoch
                &&(!booth->shared||!booth->shared->active()),
                syzygy::object({{"accepted",accepted},{"status",booth->status.getText()}}));
        }
        booth->decks[0].track.reset();booth->decks[0].playing=false;

        // Analysis must settle before room entry can use a Solo track.
        booth->decks[0].loadSource=m4a;booth->decks[0].analysisInFlight=true;
        const auto preparingGeneration=booth->decks[0].generation;
        const bool loadingAccepted=booth->enterRoom(syzygy::object({{"name","Guard"},{"service","offline"},
            {"room","LOCAL"},{"mode","host"}}));
        record("loading-host",!loadingAccepted&&booth->status.getText().contains("Wait for analysis")
            &&booth->decks[0].generation==preparingGeneration&&booth->decks[0].loadSource==m4a,
            syzygy::object({{"accepted",loadingAccepted},{"status",booth->status.getText()}}));
        booth->decks[0].loadSource=File{};booth->decks[0].analysisInFlight=false;

        syzygy::writeJson(out,syzygy::object({{"status",pass?"PASS":"FAIL"},{"checks",checks}}));
        if(!pass)setApplicationReturnValue(1);
        quit();return;
    }
    if(args.size()>=2 && (args[0]=="--capture" || args[0]=="--capture-render" || args[0]=="--capture-four")) {
            probe=std::make_unique<EventLoopProbe>();
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File image(args[1]);
            const auto capture=[this,booth,image] {
                FileOutputStream output(image);PNGImageFormat png;png.writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),output);
                syzygy::writeJson(image.withFileExtension("json"),syzygy::object({{"nativeJUCE",true},{"chromium",false},
                    {"audioDeviceOpened",false},{"loaded",booth->decks[0].track!=nullptr},
                    {"status",booth->status.getText()},
                    {"error",booth->decks[0].track?String{}:booth->decks[0].wave.status},
                    {"bpm",booth->decks[0].track?booth->decks[0].track->bpm:0},
                    {"duration",booth->decks[0].track?booth->decks[0].track->duration:0},
                    {"analysisError",booth->decks[0].analysisError},{"cacheHit",booth->decks[0].track?booth->decks[0].track->analysisCacheHit:false},
                    {"prepared",booth->decks[0].track?booth->decks[0].track->prepared:false},
                    {"analysisWorkerInvoked",booth->decks[0].track?booth->decks[0].track->analysisWorkerInvoked:false},
                    {"gridBpm",booth->decks[0].grid.value.bpm},
                    {"gridVariable",booth->decks[0].grid.value.variable},
                    {"gridBeatCount",static_cast<int>(booth->decks[0].grid.value.beats.size())},
                    {"temporaryDirectory",booth->tempRoot.getFullPathName()},
                    {"loadedDecks",static_cast<int>(std::count_if(booth->decks.begin(),booth->decks.end(),[](const Deck& d){return d.track!=nullptr;}))},
                    {"messageLoop",probe->report()}}));
                if(booth->afterLoad && !booth->decks[0].track)setApplicationReturnValue(1);
                quit();
            };
            if(args.size()==3){
                if(args[0]=="--capture-four") {
                    auto completions=std::make_shared<int>(0);
                    booth->afterLoad=[this,booth,image,capture,completions]{if(++*completions<4)return;
                        if(std::any_of(booth->decks.begin(),booth->decks.end(),[](const Deck& d){return d.track==nullptr;})){setApplicationReturnValue(1);capture();return;}
                        booth->afterRender=[this,capture](bool success,File){if(!success)setApplicationReturnValue(1);capture();};booth->renderProgramme(image.withFileExtension("f32"));};
                    for(size_t i=0;i<4;++i)booth->load(i,File(args[2]));return;
                }else if(args[0]=="--capture-render") {
                    booth->afterLoad=[this,booth,image,capture]{if(!booth->decks[0].track){capture();return;}
                        booth->afterRender=[this,capture](bool success,File){if(!success)setApplicationReturnValue(1);capture();};booth->renderProgramme(image.withFileExtension("f32"));};
                }else booth->afterLoad=capture;
                booth->load(0,File(args[2]));
            }
            else Timer::callAfterDelay(500,capture);
        }
    }
    void shutdown() override{frameProfiler.reset();waveWindowProfiler.reset();libraryWindowProfiler.reset();librarySourceProfiler.reset();deckStateProbe.reset();testTimer.reset();roomProbe.reset();probe.reset();window.reset();LookAndFeel::setDefaultLookAndFeel(nullptr);textLookAndFeel.reset();if(temporaryTestProfile!=File{}&&temporaryTestProfile.getParentDirectory()==File::getSpecialLocation(File::tempDirectory)&&temporaryTestProfile.getFileName().startsWith("SyzygyNative-acceptance-")&&!temporaryTestProfile.isSymbolicLink())temporaryTestProfile.deleteRecursively();}
private:

    std::unique_ptr<FrameProfile> frameProfiler;
    std::unique_ptr<WaveWindowProfile> waveWindowProfiler;
    std::unique_ptr<LibraryWindowProfile> libraryWindowProfiler;
    std::unique_ptr<LibrarySourceProfile> librarySourceProfiler;
    void sharedMixerProbe(const File& configFile,const File& output){
            auto* booth=static_cast<Booth*>(window->getContentComponent());const File out(output);out.getParentDirectory().createDirectory();
            try{auto config=syzygy::readJson(configFile);if(!config.isObject())throw std::runtime_error("Invalid shared mixer configuration");
                const bool sourceSoftware=config["sourceSoftware"]==var(true);
                const bool sourceMeasured=sourceSoftware&&config["sourceMeasuredCallback"]==var(true);
                if(sourceSoftware){
                   #if defined(SYZYGY_SOURCE_ONLY)
                    const auto service=config["service"].toString();
                    const auto port=service.fromFirstOccurrenceOf("http://127.0.0.1:",false,false);
                    const bool loopback=service.startsWith("http://127.0.0.1:")&&port.containsOnly("0123456789")
                        &&port.getIntValue()>0&&port.getIntValue()<=65535;
                    const bool publicRoom=config["sourcePublicRoom"]==var(true)&&service=="https://rooms.alexspi.nz";
                    if(!loopback&&!publicRoom)
                        throw std::runtime_error("Source room acceptance requires loopback or the explicit public OpenBooth service");
                    if(sourceMeasured&&!loopback)throw std::runtime_error("Measured callback acceptance requires loopback");
                    const bool direct=config["sourceDirect"]==var(true);
                    config.getDynamicObject()->setProperty("direct",direct);
                    // The public direct test uses the normal client's STUN configuration.
                    if(loopback||!direct)config.getDynamicObject()->setProperty("iceServers",Array<var>{});
                    booth->master.setValue(0,dontSendNotification);
                   #else
                    throw std::runtime_error("Source room acceptance requires the source-only build");
                   #endif
                }
                struct Checks{bool started=false,finishing=false,restarting=false,networkStarted=false;int command=0;double mainsPeak=0;Array<var> errors;var capturedAudio;};auto checks=std::make_shared<Checks>();auto responsiveness=std::make_shared<EventLoopProbe>();
                if(!static_cast<bool>(config["sharedTracks"]))for(size_t d=0;d<4;++d){auto t=std::make_shared<Track>();t->pcm=booth->tempRoot.getChildFile("shared-tone-"+String(static_cast<int>(d))+".f32");t->frames=24000*60;t->sampleRate=24000;t->channels=2;t->duration=60;t->bpm=120;t->grid={120,0,{},false};t->identity=String::repeatedString(String::charToString(static_cast<juce_wchar>('a'+d)),64);t->title="Shared mixer fixture "+String(static_cast<int>(d)+1);t->bands.resize(60*150*3,40);
                    {FileOutputStream pcm(t->pcm);for(int c=0;c<2;++c)for(int i=0;i<t->frames;++i)pcm.writeFloat(static_cast<float>(.025*std::sin(i*2*MathConstants<double>::pi*(220+d*110+c*55)/24000)));}booth->decks[d].show(t);}
                booth->sharedError=[checks](String message){checks->errors.add(message);};booth->engine.captureProtocolTrace(true);
                if(static_cast<bool>(config["offlineSolo"])){booth->shared=std::make_unique<syzygy::SharedSession>();checks->networkStarted=true;}else if(config["seedSolo"].isObject()){
                    booth->shared=std::make_unique<syzygy::SharedSession>();const auto seed=config["seedSolo"];booth->load(static_cast<size_t>(jlimit(0,3,static_cast<int>(seed["deck"]))),File(seed["source"].toString()),seed["preparation"]);
                }else {booth->startShared(config);checks->networkStarted=true;}
                const bool deviceFree=sourceSoftware||config["deviceFreeIpc"]==var(true);
                if(deviceFree&&config["readViewPreferences"]==var(true)){
                    booth->viewPreferences=syzygy::readBoothView(syzygy::boothViewPreferencesFile());
                    booth->applyBoothView();
                }
                const auto testBudget=config["decodedAudioBudget"];
                if(testBudget.isInt()||testBudget.isDouble()){
                    const auto budget=static_cast<std::size_t>(static_cast<double>(testBudget));
                    booth->decodedAudioBudgetForTest=static_cast<juce::int64>(budget);
                    booth->engine.setSourcePcmBudgetForTest(budget);
                }
                const auto startProbeAudio=[booth,out,deviceFree,sourceSoftware,sourceMeasured]{
                   #if defined(SYZYGY_SOURCE_ONLY)
                    if(sourceSoftware){
                        booth->routing.setSelectedId(2,dontSendNotification);
                        booth->startSourceSoftware(true,sourceMeasured);
                        return;
                    }
                   #endif
                    if(deviceFree){booth->routing.setSelectedId(2,dontSendNotification);booth->startSimulation(out.withFileExtension("ipc.json"),4,true);}else booth->startMutedCheck();};if(deviceFree||static_cast<bool>(config["deferAudio"]))booth->audioStarter=[startProbeAudio]{startProbeAudio();return true;};if(!static_cast<bool>(config["deferAudio"]))startProbeAudio();
                auto transferEvents=std::make_shared<Array<var>>();booth->observeSharedTrack=[transferEvents](const var& e){if(transferEvents->size()<128)transferEvents->add(e);};
                const bool failTerminal=SystemStats::getEnvironmentVariable("SYZYGY_PROBE_FAIL_TERMINAL_WRITE","")=="1";
                auto stateWriter=std::make_shared<syzygy::ProbeStateWriter>(out,[failTerminal](const var& snapshot){
                    if(failTerminal&&snapshot["status"].toString()=="CAPTURED")
                        throw std::runtime_error("Injected terminal probe write failure");
                });
                const auto write=[booth,checks,responsiveness,transferEvents,deviceFree,sourceSoftware,sourceMeasured,stateWriter](const String& state){Array<var> rows;const auto snapshot=booth->engine.snapshot();const auto nativeNow=booth->engine.nowNs();const auto sessionNow=booth->shared->now();for(size_t i=0;i<4;++i){const auto& d=booth->decks[i];const auto& p=snapshot.decks[i];rows.add(syzygy::object({{"unloadCalls",static_cast<int64>(booth->deckUnloadCalls[i])},{"uploadCalls",static_cast<int64>(booth->deckUploadCalls[i])},{"publishCalls",static_cast<int64>(booth->deckPublishCalls[i])},{"preflightStarts",static_cast<int64>(booth->loadPreflightStarts[i])},{"loadSource",d.loadSource.getFullPathName()},{"identity",d.track?d.track->identity:String{}},{"analysisHash",d.track?d.track->analysisHash:String{}},{"quantization",d.quantization().encode()},{"quantizeDivision",d.quantizeDivision.getSelectedId()},{"masterTempo",booth->mt[i].getToggleState()},{"vinyl",d.vinyl.getToggleState()},{"sharedAnalysis",d.track&&d.track->fromSharedAnalysis},{"analysisWorker",d.track&&d.track->analysisWorkerInvoked},{"analysisInFlight",d.analysisInFlight},{"analysisReadyPending",d.pendingAnalysis!=nullptr},{"analysisError",d.analysisError},{"localPreparing",booth->localPreparing[i]},{"retryVisible",d.retryTransfer.isVisible()},{"metadata",d.metadata.getText()},{"metadataTooltip",booth->decks[i].metadata.getTooltip()},{"prepared",d.track&&d.track->prepared},{"ready",d.engineReady},{"playing",d.playing},{"nativePlaying",p.playing},{"nativeTrackId",booth->engine.expectedTrackId(static_cast<int>(i))},{"position",p.pos},{"sessionAtPosition",sessionNow+(p.hostNs-nativeNow)*1e-6},{"gridBpm",d.grid.value.bpm},{"gridOrigin",d.grid.value.origin},{"gridText",d.grid.bpm.getText()},{"gridVariable",d.grid.value.variable},{"gridBeatCount",static_cast<int>(d.grid.value.beats.size())},{"gridFirstBeat",d.grid.value.beats.empty()?var{}:var(d.grid.value.beats.front())},{"gridLastBeat",d.grid.value.beats.empty()?var{}:var(d.grid.value.beats.back())},{"baseGridBpm",d.grid.original.bpm},{"baseGridOrigin",d.grid.original.origin},{"gridPackets",static_cast<int64>(booth->sharedGridSent[i])},{"rate",d.playbackRate},{"nominalRate",d.nominalRate},{"pitchValue",booth->rate[i].getValue()},{"pitchRange",booth->rate[i].rangeText()},{"tempoReset",booth->rate[i].resetActive()},{"syncOn",d.syncButton.getToggleState()},{"tempoMaster",d.masterButton.getToggleState()},{"syncEnabled",d.syncButton.isEnabled()},{"startupPending",d.startupPending},{"queuedStart",d.queuedStart},{"playText",d.play.getButtonText()},{"localPending",[booth,i,nativeNow]{const auto p=booth->soloTimeline.pending(static_cast<int>(i),nativeNow*1e-6);return p?syzygy::object({{"at",p->at},{"pos",p->position},{"rate",p->rate},{"playing",p->playing}}):var{};}()},{"localTransport",[booth,i,nativeNow]{const auto p=booth->soloTimeline.at(static_cast<int>(i),nativeNow*1e-6);return syzygy::object({{"at",p.at},{"pos",p.position},{"rate",p.rate},{"playing",p.playing},{"slide",p.slide}});}()},{"waveBytes",static_cast<int>(d.wave.bandBytes())},{"rgbBytes",static_cast<int>(d.wave.rgbBytes())},{"cueCountdown",d.cueCountdown.getText()},{"cueSuggestions",[&d]{Array<var> slots;for(const auto& cue:d.suggestions)slots.add(cue);return var(slots);}()},{"cueBank",[&d]{Array<var> slots;for(size_t slot=0;slot<8;++slot)slots.add(d.hotRecord(slot));return var(slots);}()},{"loop",d.loopRecord()},{"loopAtNow",booth->shared->timelines.loopAt(static_cast<int>(i),sessionNow)},{"transportAtNow",booth->shared->timelines.transportAt(static_cast<int>(i),sessionNow)},{"uiPosition",d.wave.position},{"mainCuePoint",d.cuePoint},{ "cueHeld",d.cueHeld},{"cueWasPlaying",d.cueWasPlaying},{"cueA",d.wave.hotCues[0]?var(*d.wave.hotCues[0]):var{}},{"cueLabelA",d.hotLabels[0]},{"cueColorA",static_cast<int64>(d.hotColors[0].getARGB())},{"status",d.wave.status},{"anchorPos",booth->displayAnchors[i].pos},{"anchorNs",booth->displayAnchors[i].at},{"nativeNs",p.hostNs},{"renderedPosition",snapshot.servoLatest[i].position},{ "rawPosition",snapshot.servoLatest[i].rawPosition},{"rawHostNs",snapshot.servoLatest[i].renderHostNs},{"nativeJogging",snapshot.servoLatest[i].jogging&&(snapshot.anchorLatest[i].trackId!=snapshot.servoLatest[i].trackId||snapshot.anchorLatest[i].contextSeconds<snapshot.servoLatest[i].contextSeconds)},{"nativeAnchor",syzygy::object({{"sequence",static_cast<int64>(snapshot.anchorLatest[i].sequence)},{"pos",snapshot.anchorLatest[i].position},{"hostNs",snapshot.anchorLatest[i].renderHostNs},{"trackId",snapshot.anchorLatest[i].trackId},{"correlated",snapshot.anchorLatest[i].correlated}})},{"anchorValid",booth->displayAnchors[i].valid}}));}Array<var> cue;for(const auto& c:booth->channels)cue.add(c.cue.getToggleState());stateWriter->post(syzygy::object({{"status",state},{"commandId",checks->command},{"audioDeviceOpened",booth->audioReady&&!deviceFree},{"engineSimulation",deviceFree&&!sourceSoftware},{"sourceSoftware",sourceSoftware},{"sourceMeasuredCallback",sourceMeasured},{"engineRunning",booth->engine.running()},{"audiblePlayback",false},{"outputGates",sourceSoftware?"SOURCE SOFTWARE - NO DEVICE":deviceFree?"SIMULATED - NO DEVICE":"hold=0/mainOut=0"},{"mainsPeak",checks->mainsPeak},{"session",booth->shared->diagnostics()},{"transportEvidence",booth->shared->readTransportEvidence()},{"errors",checks->errors},{"ready",booth->audioReady&&std::all_of(booth->decks.begin(),booth->decks.end(),[](const Deck& d){return d.engineReady;})},{"recording",booth->recording},{"recordFinalizing",booth->recordFinalizing},{"recordingFinalizerHeld",booth->recordingGateEnteredForTest&&booth->recordingGateEnteredForTest->load()},{"acceptanceProfile",SystemStats::getEnvironmentVariable("SYZYGY_NATIVE_PREVIEW_HOME","")},{"recordingReport",booth->engine.recorder.report()},{"programmeOutput",booth->engine.programmeOutput.report()},{"programmePanel",booth->programmeWindow?booth->programmeWindow->panel->report():var{}},{"privateCue",cue},{"master",booth->master.getValue()},{"phonesLevel",booth->phonesLevel.getValue()},{"phonesMix",booth->phonesMix.getValue()},{"servo",booth->sharedServoDiagnostics()},{"fxGrid",booth->fxGridObservation},{"colorControls",booth->sharedColorValues()},{"fxControls",booth->sharedFxValues()},{"jogRuntime",booth->sharedJogDiagnostics()},{"capturedAudio",checks->capturedAudio},{"nativeNowNs",nativeNow},{"nativeServoSamples",static_cast<int64>(snapshot.servoSamples)},{"nativeServoDropped",static_cast<int64>(snapshot.servoDropped)},{"nativeAnchorSamples",static_cast<int64>(snapshot.anchorSamples)},{"nativeAnchorDropped",static_cast<int64>(snapshot.anchorDropped)},{"nativeProtocol",booth->engine.protocolTrace()},{"nativeRenderClockReady",booth->engine.renderClockReady()},{"message",booth->status.getText()},{"messageLoop",responsiveness->report()},{"transferEvents",*transferEvents},{"performance",booth->performanceWindow?booth->performanceWindow->panel->report():var{}},{"performancePolling",booth->performanceWindow&&booth->performanceWindow->panel->polling()},{"audioPanel",booth->audioWindow?booth->audioWindow->panel->report():var{}},{"audioPanelVisible",booth->audioWindow&&booth->audioWindow->isVisible()},{"deviceInToolbar",booth->outputDevice.getParentComponent()==booth&&booth->outputDevice.isVisible()},{"audioSummary",booth->audioSummary.getText()},{"roomPanel",booth->roomWindow?syzygy::object({{"visible",booth->roomWindow->isVisible()},{"polling",booth->roomWindow->panel->polling()},{"connection",booth->roomWindow->panel->connectionText()},{"toolbar",booth->roomState.getText()},{"name",booth->roomWindow->panel->djName.getText()},{"hostEnabled",booth->roomWindow->panel->host.isEnabled()},{"joinEnabled",booth->roomWindow->panel->join.isEnabled()},{"leaveEnabled",booth->roomWindow->panel->leave.isEnabled()}}):var{}},{"libraryState",[booth]{Array<var> rows;auto& browser=booth->library;if(auto* tracks=browser.catalog["tracks"].getArray())for(int i=0;i<jmin(200,static_cast<int>(browser.visible.size()));++i)rows.add((*tracks)[browser.visible[static_cast<size_t>(i)]]);SparseSet<int> selected;const int row=browser.table.getSelectedRow();if(row>=0)selected.addRange({row,row+1});return syzygy::object({{"tracks",browser.getNumRows()},{"rows",rows},{"kind",browser.catalog["sourceKind"]},{"watching",booth->libraryWatch.isTimerRunning()},{"reading",booth->libraryReadPending()},{"generation",static_cast<int64>(booth->libraryGeneration)},{"drag",browser.getDragSourceDescription(selected)},{"status",browser.status.getText()}});}()},{"sharedTracksEnabled",booth->sharedTracks},{"decodedAudioBudgetForTest",static_cast<juce::int64>(booth->decodedAudioBudgetForTest)},{"pendingPublications",static_cast<int>(booth->publications.size())},{"sharedAssetCount",static_cast<int>(booth->sharedAssets.size())},{"preparationHeld",booth->heldSharedPreparationForTest&&!booth->heldSharedPreparationForTest->load()},{"preparationCallbacks",booth->sharedPreparationCallbacksForTest},{"decks",rows},{"audioReady",booth->audioReady},{"musicalTimelineShared",booth->sharedTracks},{"outputChannels",booth->engine.snapshot().channels},{"temporaryDirectory",booth->tempRoot.getFullPathName()}}));};
                const auto began=Time::getMillisecondCounterHiRes();const auto duration=jlimit(3000,60000,config["durationMs"].isVoid()?30000:static_cast<int>(config["durationMs"]));const auto controls=out.withFileExtension("commands.json");
                testTimer=std::make_unique<CallbackTimer>();testTimer->action=[this,booth,out,checks,write,stateWriter,began,duration,controls,config,startProbeAudio,deviceFree]{const auto now=Time::getMillisecondCounterHiRes();checks->mainsPeak=std::max(checks->mainsPeak,booth->engine.snapshot().mainsPeak);
                    if(!checks->networkStarted&&booth->audioReady){const auto seed=config["seedSolo"];const auto i=static_cast<size_t>(jlimit(0,3,static_cast<int>(seed["deck"])));auto& d=booth->decks[i];if(d.track&&d.engineReady){d.seek(seed["cuePoint"]);if(d.setCueAtPlayhead()){if(syzygy::validLoopState(seed["loop"])){d.applyLoopState(seed["loop"]);d.sendLoop();}booth->startShared(config);checks->networkStarted=true;}}}
                    if(!checks->started&&booth->audioReady&&(static_cast<bool>(config["offlineSolo"])||booth->sharedTracks||std::all_of(booth->decks.begin(),booth->decks.end(),[](const Deck& d){return d.engineReady;}))){checks->started=true;if(!booth->sharedTracks&&!static_cast<bool>(config["offlineSolo"]))for(auto& d:booth->decks)d.transport(0,true,false);booth->startRecording(out.withFileExtension("wav"));}
                    if(controls.existsAsFile()&&controls.getSize()<8*1024*1024)try{const auto input=syzygy::readJson(controls);if(auto* commands=input.getArray())for(const auto& row:*commands){const int id=row["id"];if(id<=checks->command)continue;checks->command=id;const auto m=row["command"];const auto t=m["t"].toString();
                        if(t=="transport-evidence")booth->shared->requestTransportEvidence();
                        else if(t=="native-loop")booth->engine.command(syzygy::object({{"t","loop"},{"deck",m["deck"]},{"active",m["active"]},{"startSec",m["start"]},{"endSec",m["end"]},{"at_ns",m["at_ns"].isVoid()?var(booth->engine.nowNs()+static_cast<int64>(static_cast<double>(m["delayMs"])*1e6)):m["at_ns"]}}));
                        else if(t=="native-place")booth->engine.command(syzygy::object({{"t","transport"},{"deck",m["deck"]},{"pos",m["pos"]},{"rate",1.},{"playing",true},{"immediate",false},{"seamless",false},{"releaseJog",m["releaseJog"].isVoid()?var(true):m["releaseJog"]},{"at_ns",m["at_ns"].isVoid()?var(booth->engine.nowNs()+static_cast<int64>(static_cast<double>(m["delayMs"])*1e6)):m["at_ns"]}}));
                        else if(t=="servo-fault"){const auto i=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])));booth->displayAnchors[i].valid=false;const auto observed=booth->engine.snapshot().decks[i];const auto at=booth->engine.nowNs();const auto pos=observed.pos+(at-observed.hostNs)*1e-9*booth->decks[i].playbackRate*booth->sharedServo[i].policy.clockTrim;booth->engine.command(syzygy::object({{"t","transport"},{"deck",static_cast<int>(i)},{"pos",pos+static_cast<double>(m["offset"])},{"at_ns",at},{"rate",booth->decks[i].playbackRate},{"playing",booth->decks[i].playing},{"immediate",false},{"seamless",false},{"releaseJog",false}}));}
                        else if(t=="servo-clock-step")booth->shared->lastClockStepPerf=syzygy::SharedSession::localNow();
                       #if defined(SYZYGY_SOURCE_ONLY)
                        else if(t=="capture-phones-peak"&&config["sourceSoftware"]==var(true))
                            checks->capturedAudio=syzygy::object({{"phonesPeak",booth->engine.sourcePhonesPeak()}});
                       #endif
                        else if(t=="finish-recording")booth->finishRecording();
                        else if(t=="finish-probe"&&deviceFree){
                            checks->finishing=true;
                            booth->finishRecording();
                        }
                        else if(t=="begin-capture")booth->engine.beginProgrammeCapture();
                        else if(t=="finish-capture"){const auto data=booth->engine.programmeCapture();if(m["save"].isBool()&&static_cast<bool>(m["save"])){FileOutputStream raw(out.getSiblingFile(out.getFileNameWithoutExtension()+"-capture.f32"));raw.setPosition(0);raw.truncate();for(float v:data)raw.writeFloat(v);}double sum=0,energy=0;bool finite=true;for(float v:data){sum+=v;energy+=v*v;finite&=std::isfinite(v);}const double mean=data.empty()?0:sum/data.size();checks->capturedAudio=syzygy::object({{"channels",1},{"sampleRate",booth->engine.snapshot().rate},{"scope","Diagnostic mono programme-left; stereo is in the recording"},{"frames",static_cast<int>(data.size())},{"finite",finite},{"mean",mean},{"rms",data.empty()?0:std::sqrt(energy/data.size())},{"acRms",data.empty()?0:std::sqrt(std::max(0.,energy/data.size()-mean*mean))}});}
                        else if(t=="native-jog")booth->engine.command(syzygy::object({{"t","jog"},{"deck",m["deck"]},{"active",m["active"]},{"scratch",m["scratch"]},{"hand",m["hand"]},{"deadStop",m["deadStop"]}}),static_cast<double>(m["delayMs"])*.001);
                        else if(t=="servo-native-jog")booth->engine.command(syzygy::object({{"t","jog"},{"deck",m["deck"]},{"active",m["active"]},{"scratch",true},{"hand",0}}));
                        else if(t=="restart-audio"){booth->stopAudio();checks->restarting=true;}else if(t=="simulate-engine-failure"&&deviceFree)booth->engine.send(syzygy::object({{"t","test-truncated-tap"}}));else if(t=="simulate-registration-failure"&&deviceFree){const auto deck=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])));auto armed=std::make_shared<bool>(true);booth->registrationSourceForTest=[booth,deck,armed](size_t i,File& source){if(i==deck&&*armed){*armed=false;source=booth->tempRoot.getNonexistentChildFile("missing-registration-source",".wav");}};}else if(t=="simulate-registration-replay"&&deviceFree){const auto deck=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])));auto armed=std::make_shared<bool>(true);const auto event=m["event"].clone();booth->registrationSourceForTest=[booth,deck,armed,event](size_t i,File&){if(i==deck&&*armed){*armed=false;booth->sharedTrackEvent(event);}};}else if(t=="simulate-track-event"&&deviceFree&&(m["event"]["t"].toString()=="track-error"||m["event"]["t"].toString()=="track-registered"))booth->sharedTrackEvent(m["event"]);else if(t=="simulate-receive-failure"&&deviceFree){const int deck=m["deck"];auto armed=std::make_shared<bool>(true);booth->receiveRequestForTest=[booth,deck,armed](const var& request){if(*armed&&static_cast<int>(request["deck"])==deck){*armed=false;booth->shared->releaseTrack(request["identity"].toString(),request["analysisHash"].toString());booth->sharedTrackEvent(syzygy::object({{"t","track-error"},{"operation","receive"},{"from",request["peer"]},{"identity",request["identity"]},{"analysisHash",request["analysisHash"]},{"message","Interrupted receiving fixture"}}));}};}else if((t=="hold-shared-preparation"||t=="fail-shared-preparation")&&deviceFree){const int deck=m["deck"];const bool fail=t=="fail-shared-preparation";auto armed=std::make_shared<bool>(true);booth->sharedPreparationForTest=[booth,deck,fail,armed](size_t i,File& source,std::shared_ptr<std::atomic_bool>& gate){if(*armed&&static_cast<int>(i)==deck){*armed=false;if(fail)source=booth->tempRoot.getChildFile("missing-received-fixture.wav");else {gate=std::make_shared<std::atomic_bool>(false);booth->heldSharedPreparationForTest=gate;}}};}else if(t=="release-shared-preparation"&&deviceFree){if(booth->heldSharedPreparationForTest)booth->heldSharedPreparationForTest->store(true);}else if(t=="programme-output"&&deviceFree){const auto action=m["action"].toString();if(action=="start")booth->setProgrammeOutput(true);else if(action=="stop")booth->setProgrammeOutput(false);else if(action=="pressure")booth->engine.programmeOutput.push(nullptr,nullptr,65536);else if(action=="invalid"){const float invalid=std::numeric_limits<float>::quiet_NaN();booth->engine.programmeOutput.push(&invalid,&invalid,1);}else if(action=="record-stop")booth->finishRecording();else if(action=="show")booth->showProgrammeOutput();else if(action=="close"&&booth->programmeWindow)booth->programmeWindow->closeButtonPressed();else if(action=="snapshot"&&booth->programmeWindow){FileOutputStream image(out.getSiblingFile("programme-panel.png"));image.setPosition(0);image.truncate();PNGImageFormat().writeImageToStream(booth->programmeWindow->panel->createComponentSnapshot(booth->programmeWindow->panel->getLocalBounds()),image);}}else if(t=="fixture-tap"&&deviceFree)booth->engine.send(syzygy::object({{"t","test-chunked-tap"}}));else if(t=="hold-record-finalization"&&deviceFree){auto entered=std::make_shared<std::atomic_bool>(false);booth->recordingGateEnteredForTest=entered;booth->recordingJobs.addJob(new Job([entered,closing=booth->closing]{entered->store(true);while(!closing->load())Thread::sleep(1);}),true);booth->finishRecording();}else if(t=="close-app"&&deviceFree){write("CLOSING");testTimer->stopTimer();window->closeButtonPressed();return;}else if(t=="retry-transfer")booth->decks[static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])))].retryTransfer.onClick();else if(t=="capture-booth"&&deviceFree){FileOutputStream image(out.getSiblingFile(out.getFileNameWithoutExtension()+"-booth.png"));PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),image);}
                        else if(t=="generate-auto-cues"&&deviceFree){
                            const auto i=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])));
                            booth->generateAutoCues(i,true);
                        }else if(t=="audition-auto-cue"&&deviceFree){
                            auto& d=booth->decks[static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])))];
                            const auto i=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["slot"])));
                            if(!d.wave.hotCues[i]&&d.suggestions[i].isObject())d.auditionSuggestion(d.suggestions[i]["timeSec"]);
                        }else if(t=="record-recovered-take"&&deviceFree)booth->startRecording(out.withFileExtension("recovered.wav"));
                        else if(t=="load")booth->load(static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"]))),File(m["source"].toString()),m["preparation"]);
                        else if(t=="load-during-clock-loss"&&deviceFree){
                            const auto deck=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])));
                            auto& clock=booth->shared->clock;
                            if(!booth->sharedTrackMode()||clock.isHost||!clock.synced()||booth->audioReady||
                               !booth->decks[deck].startupPending||!booth->pendingAudioPlays[deck]){
                                checks->errors.add("Clock-loss fixture requires a synced guest with a pending first PLAY");
                            }else{
                                // Force only the admission check to see an unavailable clock.
                                ScopedValueSetter<decltype(clock.samples)> unavailable(clock.samples,{});
                                booth->load(deck,File(m["source"].toString()),m["preparation"]);
                                if(booth->status.getText()!="Wait for the shared clock before loading")
                                    checks->errors.add("Load was not rejected for clock loss");
                                if(!booth->decks[deck].startupPending||!booth->pendingAudioPlays[deck])
                                    checks->errors.add("Clock-rejected load dropped first PLAY");
                            }
                        }
                        else if(t=="memory-budget")booth->decodedAudioBudgetForTest=static_cast<juce::int64>(m["bytes"]);
                        else if(t=="library-catalog"&&deviceFree)booth->library.setCatalog(m["catalog"]);
                        else if(t=="library-resolve"&&deviceFree){const auto map=m["map"].clone();const auto root=m["root"].toString();booth->libraryPreflightForTest=[map,root](const File& requestedRoot,int id,const String& contentId){
                            const auto entry=map[Identifier(String(id))];
                            if(requestedRoot.getFullPathName()!=root||entry["contentId"].toString()!=contentId)
                                throw std::runtime_error("Frozen library selection changed");
                            return entry["preparation"];
                        };}
                        else if(t=="library-hold"&&deviceFree){auto gate=std::make_shared<std::atomic_bool>(false);booth->heldLibraryPreflightForTest=gate;booth->libraryPreflightGateForTest=[gate](size_t,std::shared_ptr<std::atomic_bool>& out){out=gate;};}
                        else if(t=="hold-room-registration"&&deviceFree){booth->holdRegistrationForTest=true;booth->heldRegistrationForTest=var{};}
                        else if(t=="release-room-registration"&&deviceFree){
                            booth->holdRegistrationForTest=false;
                            auto event=std::exchange(booth->heldRegistrationForTest,var{});
                            if(event.isObject())booth->sharedTrackEvent(event);
                        }
                        else if(t=="library-release"&&deviceFree){if(booth->heldLibraryPreflightForTest)booth->heldLibraryPreflightForTest->store(true);}
                        else if(t=="library-unhold"&&deviceFree){booth->libraryPreflightGateForTest=nullptr;}
                        else if(t=="library-load"&&deviceFree)booth->loadUsb(static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"]))),File(m["root"].toString()),static_cast<int>(m["id"]),m["contentId"].toString());
                        else if(t=="hot"){const auto d=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])));booth->decks[d].activateHot(static_cast<size_t>(jlimit(0,7,static_cast<int>(m["slot"]))),static_cast<bool>(m["replace"]),static_cast<bool>(m["erase"]));}
                        else if(t=="cue-button"){const auto d=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])));booth->decks[d].cuePress(m["held"],m["shift"]);}
                        else if(t=="manual-in"){const auto d=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])));booth->decks[d].manualIn();}
                        else if(t=="nudge"||t=="jog-input"||t=="jog-release"||t=="scrub-start"||t=="scrub-to"){
                            auto& d=booth->decks[static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])))];const auto at=Time::getMillisecondCounterHiRes();if(t=="nudge")d.nudge(m["direction"],m["down"],m["fine"]);else if(t=="jog-input")d.jog.input(m["hand"],m["scratch"],at,m["held"]);else if(t=="jog-release")d.jog.end(at,true);else if(t=="scrub-start")d.jog.beginScrub(at);else d.jog.scrubTo(m["distance"],at);
                        }
                        else if(t=="sync-enable"){const auto i=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])));booth->decks[i].syncButton.setToggleState(m["on"],dontSendNotification);booth->decks[i].syncButton.onClick();if(booth->decks[i].syncButton.getToggleState()!=static_cast<bool>(m["on"]))checks->errors.add("SYNC input rejected");}
                        else if(t=="sync-master"){const auto i=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])));booth->decks[i].masterButton.onClick();if(!booth->decks[i].masterButton.getToggleState())checks->errors.add("Master input rejected: deck="+String(static_cast<int>(i))+" selected="+String(booth->soloMaster)+" ready="+String(static_cast<int>(booth->decks[i].engineReady))+" bpm="+String(booth->decks[i].grid.value.bpm)+" shared="+String(static_cast<int>(booth->sharedTrackMode())));}
                        else if(t=="cursor"){if(!booth->shared->publishCursor(m["x"],m["y"],m["target"].toString(),m["u"],m["v"],m["pressed"]))checks->errors.add("Cursor input rejected");}
                        else if(t=="cursor-snapshot"){FileOutputStream image(out.getSiblingFile(out.getFileNameWithoutExtension()+"-cursor.png"));image.setPosition(0);image.truncate();PNGImageFormat().writeImageToStream(booth->createComponentSnapshot(booth->getLocalBounds()),image);}
                        else if(t=="audio-ui"){booth->showAudio();const auto action=m["action"].toString();if(action=="close")booth->audioWindow->closeButtonPressed();else if(action=="toggle")booth->audioButton.onClick();else if(action=="scan")booth->refreshDevice.onClick();else if(action=="snapshot"){booth->audioWindow->panel->refresh();FileOutputStream image(out.getSiblingFile(out.getFileNameWithoutExtension()+"-audio.png"));image.setPosition(0);image.truncate();PNGImageFormat().writeImageToStream(booth->audioWindow->panel->createComponentSnapshot(booth->audioWindow->panel->getLocalBounds()),image);}}
                        else if(t=="audio-stop")booth->stopAudio();
                        else if(t=="audio-start-failure"){if(static_cast<bool>(m["on"]))booth->audioStarter=[] {return false;};else booth->audioStarter=[startProbeAudio]{startProbeAudio();return true;};}
                        else if(t=="midi-axis"){syzygy::MidiRouter router;syzygy::MidiBinding binding;binding.target=m["target"].toString();binding.source={1,0,16,0};binding.mode=m["mode"].toString();router.bind(binding);router.emit=[booth](const auto& e){booth->midiAction(e);};router.accept({1,0,16,jlimit(0,127,static_cast<int>(m["value"]))});}
                        else if(t=="midi-button"){syzygy::MidiRouter router;router.layered=static_cast<bool>(m["upperBank"]);if(router.layered)router.layers={2,3};syzygy::MidiBinding binding;binding.target=m["target"].toString();binding.source={0,0,60,0};binding.mode="button";router.bind(binding);router.emit=[booth](const auto& e){booth->midiAction(e);};router.accept({0,0,60,127});router.accept({0,0,60,0});}
                        else if(t=="sync-plan")booth->shared->syncPlan(m["deck"],m["plan"]);
                        else if(t=="plan-replay")booth->shared->retransmitSyncPlan(m["facts"]);
                        else if(t=="scheduled-transport")booth->shared->transport(m["deck"],m["pos"],m["rate"].isVoid()?1.:static_cast<double>(m["rate"]),m["playing"],static_cast<bool>(m["launch"]),static_cast<bool>(m["seamless"]),static_cast<bool>(m["ramp"]),m["at"]);
                        else if(t=="jog-replay")booth->shared->retransmitJog(m["fact"]);
                        else if(t=="manual-out"||t=="auto-loop"||t=="reloop"||t=="loop-resize"||t=="loop-adjust"||t=="quantize"){
                            auto& d=booth->decks[static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])))];if(t=="manual-out")d.manualOut();else if(t=="auto-loop")d.toggleLoop();else if(t=="reloop")d.reloop();else if(t=="loop-resize")d.resizeLoop(m["factor"]);else if(t=="quantize"){if(!m["division"].isVoid())d.quantizeDivision.setSelectedId(jlimit(1,6,static_cast<int>(m["division"])),dontSendNotification);d.quantize.setToggleState(m["on"],dontSendNotification);if(d.onQuantization)d.onQuantization();}else {d.loopAdjust=static_cast<int>(m["boundary"]);d.adjustBoundary(m["position"]);}
                        }
                        else if(t=="loop-edit")booth->shared->loop(m["deck"],m["state"],m["placement"],m["at"].isVoid()?std::nullopt:std::optional<double>{static_cast<double>(m["at"])});
                        else if(t=="cue-replay")booth->shared->retransmitCue(m["fact"]);
                        else if(t=="cue-edit")booth->shared->editCue(m["deck"],m["slot"],m["cue"],m["at"].isVoid()?std::nullopt:std::optional<double>{static_cast<double>(m["at"])});
                        else if(t=="beat-jump"){auto& d=booth->decks[static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])))];if(!m["sizeId"].isVoid())d.jumpSize.setSelectedId(jlimit(1,9,static_cast<int>(m["sizeId"])),dontSendNotification);if(static_cast<double>(m["direction"])<0)d.jumpBack.onClick();else d.jumpForward.onClick();}
                        else if(t=="play"||t=="seek"||t=="rate"||t=="unload"){const auto d=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])));if(t=="play")booth->decks[d].play.onClick();else if(t=="seek")booth->decks[d].seek(m["position"]);else if(t=="rate")booth->rate[d].setValue(m["value"],sendNotificationSync);else booth->decks[d].unload.onClick();}
                        else if(t=="grid-midi"){const auto i=jlimit(0,3,static_cast<int>(m["deck"]));booth->decks[static_cast<size_t>(i)].gridOpen=true;booth->decks[static_cast<size_t>(i)].grid.setVisible(true);booth->decks[static_cast<size_t>(i)].resized();booth->midiAction({"d"+String(i)+"@cdj-3000x:jogtop","rel",m["value"]});}
                        else if(t=="grid-edit")booth->shared->editGrid(m["deck"],m["grid"],m["at"].isVoid()?std::nullopt:std::optional<double>{static_cast<double>(m["at"])});
                        else if(t=="grid-replay")booth->shared->retransmitGrid(m["fact"]);
                        else if(t=="grid-input"){
                            auto& d=booth->decks[static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])))];const auto action=m["action"].toString();if(action=="bpm")d.grid.bpm.setText(m["text"].isString()?m["text"].toString():String(static_cast<double>(m["value"]),4),true);else if(action=="earlier")d.grid.shift(-1,static_cast<bool>(m["fine"]));else if(action=="later")d.grid.shift(1,static_cast<bool>(m["fine"]));else if(action=="beatOne")d.grid.beatOne.onClick();else if(action=="half")d.grid.half.onClick();else if(action=="double")d.grid.twice.onClick();else if(action=="constant")d.grid.constant.onClick();else if(action=="undo")d.grid.undo.onClick();else if(action=="reset")d.grid.reset.onClick();else if(action=="dragStart"){d.gridOpen=true;d.grid.setVisible(true);d.resized();d.wave.onGestureStart();}else if(action=="drag")d.wave.onGestureChange(m["value"]);else if(action=="dragEnd")d.wave.onGestureEnd();
                        }
                        else if(t=="color-select")booth->fx.color.choose(m["index"]);
                        else if(t=="color-param")booth->fx.color.parameter.setValue(m["value"],sendNotificationSync);
                        else if(t=="fx-control"){const auto path=m["path"].toString();if(booth->fx.applyControl(path,m["value"]))booth->fx.changed();}
                        else if(t=="fx-assign"){const auto i=static_cast<size_t>(jlimit(0,4,static_cast<int>(m["index"])));auto& b=booth->fx.assign[i];b.setToggleState(m["on"],dontSendNotification);b.onClick();}
                        else if(t=="master-tempo"){const auto i=static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])));booth->mt[i].setToggleState(m["on"],dontSendNotification);booth->mt[i].onClick();}
                        else if(t=="ui-control"){if(auto* slider=booth->sharedSlider(m["path"].toString()))slider->setValue(m["value"],sendNotificationSync);}
                        else if(t=="control")booth->shared->control(m["path"].toString(),m["value"],m["at"].isVoid()?std::nullopt:std::optional<double>{static_cast<double>(m["at"])});
                        else if(t=="performance-ui"){booth->showPerformance();const auto action=m["action"].toString();if(action=="show-booth")booth->getTopLevelComponent()->setVisible(true);else if(action=="close")booth->performanceWindow->closeButtonPressed();else if(action=="snapshot"){FileOutputStream image(out.getSiblingFile(out.getFileNameWithoutExtension()+"-performance.png"));image.setPosition(0);image.truncate();PNGImageFormat().writeImageToStream(booth->performanceWindow->panel->createComponentSnapshot(booth->performanceWindow->panel->getLocalBounds()),image);}}
                        else if(t=="library-ui"){const auto action=m["action"].toString();auto& browser=booth->library;if(action=="source"){booth->libraryOpen=true;browser.setVisible(true);booth->resized();browser.setRoots({File(m["root"].toString())});}
                            else if(action=="refresh-sources"&&deviceFree){
                                std::vector<File> roots;
                                if(const auto* paths=m["roots"].getArray())
                                    for(const auto& path:*paths)roots.emplace_back(path.toString());
                                booth->applyDiscoveredLibrarySources(std::move(roots));
                            }else if(action=="playlist"&&deviceFree)browser.playlists.setSelectedId(static_cast<int>(m["id"]));
                            else if(action=="search"&&deviceFree)browser.search.setText(m["query"].toString());else if(action=="select")browser.table.selectRow(m["row"]);else if(action=="load"||action=="return"){browser.target.setSelectedId(static_cast<int>(m["deck"])+1);if(action=="return")static_cast<ListBox&>(browser.table).keyPressed(KeyPress(KeyPress::returnKey));else browser.loadSelected();}else if(action=="drop")booth->decks[static_cast<size_t>(jlimit(0,3,static_cast<int>(m["deck"])))].itemDropped({m["payload"],&browser.table,{20,20}});else if(action=="show-window")booth->getTopLevelComponent()->setVisible(true);else if(action=="hide"){booth->libraryOpen=false;browser.setVisible(false);booth->resized();}else if(action=="show")booth->showLibrary();}
                        else if(t=="room-ui"){booth->showRoom();auto* p=booth->roomWindow->panel;const auto inputs=m["config"];if(inputs.isObject()){p->djName.setText(inputs["name"].toString(),false);p->service.setText(inputs["service"].toString(),false);p->roomCode.setText(inputs["code"].toString(),false);}const auto action=m["action"].toString();if(action=="host")p->host.onClick();else if(action=="join")p->join.onClick();else if(action=="leave")p->leave.onClick();else if(action=="close")booth->roomWindow->closeButtonPressed();else if(action=="snapshot"){FileOutputStream image(out.getSiblingFile(out.getFileNameWithoutExtension()+"-room.png"));PNGImageFormat().writeImageToStream(p->createComponentSnapshot(p->getLocalBounds()),image);}}
                        else if(t=="enter-room"){const bool ok=booth->enterRoom(m["config"]);if(!ok&&!static_cast<bool>(m["expectRejected"]))checks->errors.add("Room entry rejected");}
                        else if(t=="leave-room"){const bool ok=booth->leaveShared();if(!ok&&!static_cast<bool>(m["expectRejected"]))checks->errors.add("Leave Room rejected");}
                        else if(t=="reconnect")booth->shared->reconnect();else if(t=="disconnect")booth->shared->disconnect();else if(t=="handoff")booth->shared->handoff(m["peer"].toString());
                        else if(t=="monitor"){const auto field=m["field"].toString();if(field=="master")booth->master.setValue(m["value"],sendNotificationSync);else if(field=="phones")booth->phonesLevel.setValue(m["value"],sendNotificationSync);else if(field=="mix")booth->phonesMix.setValue(m["value"],sendNotificationSync);else if(field=="cue"){const int deck=m["deck"];if(deck>=0&&deck<4){booth->channels[static_cast<size_t>(deck)].cue.setToggleState(m["on"],dontSendNotification);booth->applyMonitoring();}}}
                    }}catch(...){}
                    if(checks->restarting&&!booth->recording&&!booth->recordOpening&&!booth->recordFinalizing){checks->restarting=false;startProbeAudio();}
                    if(now-began>=duration&&!checks->finishing){checks->finishing=true;booth->finishRecording();}
                    if(checks->finishing&&!booth->recording&&!booth->recordOpening&&!booth->recordFinalizing){
                        booth->stopAudio();
                        write("CAPTURED");
                        testTimer->stopTimer();
                        if(!stateWriter->stop())setApplicationReturnValue(1);
                        quit();return;
                    }
                    write("RUNNING");
                };testTimer->startTimer(100);write("RUNNING");
            }catch(const std::exception& e){syzygy::writeJson(out,syzygy::object({{"status","FAIL"},{"message",String(e.what())}}));setApplicationReturnValue(1);quit();}return;
    }
    std::unique_ptr<AppTextLookAndFeel> textLookAndFeel;
    File temporaryTestProfile;
    std::unique_ptr<syzygy::DeckStateProbe> deckStateProbe;
    std::unique_ptr<Window> window;std::unique_ptr<EventLoopProbe> probe;std::unique_ptr<CallbackTimer> testTimer;std::unique_ptr<syzygy::RoomBridge> roomProbe;
};
}
START_JUCE_APPLICATION(App)
