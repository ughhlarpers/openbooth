#pragma once
inline var waveRasterTests(const File& out){
    out.createDirectory();Array<var> rows;bool passed=true;
    const auto render=[](syzygy::Waveform& wave,float scale){Image image(Image::RGB,static_cast<int>(std::ceil(wave.getWidth()*scale)),static_cast<int>(std::ceil(wave.getHeight()*scale)),true,SoftwareImageType());Graphics g(image);g.addTransform(AffineTransform::scale(scale));wave.paint(g);return image;};
    syzygy::Waveform compact;
    compact.setSize(304,21);
    const auto hasText=[](const Image& image) {
        auto background=image.getPixelAt(0,0);
        for(int y=0;y<image.getHeight();++y)
            for(int x=0;x<image.getWidth();++x)
                if(image.getPixelAt(x,y)!=background)return true;
        return false;
    };
    const bool showsDropHint=hasText(render(compact,1));
    compact.status="Preparing track in background...";
    const bool showsStatus=hasText(render(compact,1));
    compact.overview=true;
    const bool quietOverview=!hasText(render(compact,1));
    passed&=showsDropHint&&showsStatus&&quietOverview;
    const auto compare=[&](syzygy::Waveform& wave,float scale,const String& label){wave.rasterEnabled=false;const auto original=render(wave,scale);wave.rasterEnabled=true;const auto raster=render(wave,scale);int maximum=0,changed=0;double total=0;
        for(int y=0;y<raster.getHeight();++y)for(int x=0;x<raster.getWidth();++x){const auto a=original.getPixelAt(x,y),b=raster.getPixelAt(x,y);const int error=jmax(std::abs(a.getRed()-b.getRed()),std::abs(a.getGreen()-b.getGreen()),std::abs(a.getBlue()-b.getBlue()));maximum=jmax(maximum,error);total+=error;changed+=error!=0;}
        const bool same=maximum==0;passed&=same;rows.add(syzygy::object({{"case",label},{"scale",scale},{"maximumChannelError",maximum},{"changedPixels",changed},{"meanMaximumChannelError",total/(raster.getWidth()*raster.getHeight())},{"pass",same}}));
        if(!same||label=="bands-main"){FileOutputStream a(out.getChildFile(label+"-"+String(scale)+"-original.png")),b(out.getChildFile(label+"-"+String(scale)+"-raster.png"));PNGImageFormat().writeImageToStream(original,a);PNGImageFormat().writeImageToStream(raster,b);}return raster;};
    std::vector<unsigned char> bands(150*20*3),rgb(150*20*2);for(size_t i=0;i<bands.size();++i)bands[i]=static_cast<unsigned char>((i*17+i/11)%115);for(size_t i=0;i<rgb.size();++i)rgb[i]=static_cast<unsigned char>((i*23+i/7)%256);
    for(bool overview:{false,true})for(bool packed:{false,true})for(const auto scale:{1.f,1.25f,1.5f,2.f}){
        syzygy::Waveform w;w.setBounds(0,0,421,overview?37:207);w.overview=overview;w.position=8.65;w.bpm=123.47;w.firstBeat=.137;w.loopActive=true;w.loopStart=7;w.loopEnd=9;w.loopInMark=6.5;w.hotCues[0]=7.5;w.hotCues[3]=10.1;
        w.setWaveData(packed?std::vector<unsigned char>{}:bands,packed?rgb:std::vector<unsigned char>{},20);
        const auto label=String(packed?"rgb-":"bands-")+(overview?"overview":"main");compare(w,scale,label);const auto builds=w.rasterBuildCount();render(w,scale);const auto after=w.rasterBuildCount();passed&=after==builds;
        w.position+=.4;w.hotCues[0]=6;w.hotColors[0]=0xff00ff00;w.loopStart=5;w.loopEnd=6;compare(w,scale,label+"-overlay");if(overview)passed&=w.rasterBuildCount()==after;
        const auto gridBuilds=w.rasterBuildCount();w.bpm=127.26;w.firstBeat+=.113;w.beatTimes={5.8,6.3,6.81,7.29,7.8,8.31,8.79,9.3,9.81,10.29,10.8,11.3,11.81,12.29};compare(w,scale,label+"-live-grid");passed&=w.rasterBuildCount()==gridBuilds;
        auto replacement=packed?rgb:bands;for(auto& v:replacement)v=static_cast<unsigned char>(v/2);w.setWaveData(packed?std::vector<unsigned char>{}:replacement,packed?replacement:std::vector<unsigned char>{},20);compare(w,scale,label+"-replacement");
        w.setSize(399,overview?41:199);compare(w,scale,label+"-resize");passed&=w.rasterBytes()>0;w.clearWaveData();passed&=w.rasterBytes()==0;
    }
    // Four decks, each with a main and overview view. Use the normal
    // 150-column packing and retain both encodings as prepared tracks do.
    constexpr int longSeconds=1800,shortSeconds=180,columnsPerSecond=150;
    const std::vector<unsigned char> longBands(longSeconds*columnsPerSecond*3,32);
    const std::vector<unsigned char> longRgb(longSeconds*columnsPerSecond*2,64);
    const std::vector<unsigned char> shortBands(shortSeconds*columnsPerSecond*3,16);
    const std::vector<unsigned char> shortRgb(shortSeconds*columnsPerSecond*2,48);
    std::array<syzygy::Waveform,8> views;
    const auto allocated=[&]{
        juce::int64 bytes=0;
        for(const auto& view:views)
            bytes+=static_cast<juce::int64>(view.bandCapacityBytes()+view.rgbCapacityBytes());
        return bytes;
    };
    const auto load=[&](const auto& bandData,const auto& rgbData,int seconds){
        for(auto& view:views){
            view.setWaveData(bandData,rgbData,seconds);
            passed&=view.bandBytes()==bandData.size()&&view.rgbBytes()==rgbData.size();
        }
    };
    const auto unload=[&]{
        for(auto& view:views)view.clearWaveData();
        return allocated();
    };
    Array<var> memory;
    for(int cycle=0;cycle<3;++cycle){
        load(longBands,longRgb,longSeconds);
        const auto longLoaded=allocated();
        load(shortBands,shortRgb,shortSeconds);
        const auto shortLoaded=allocated();
        const auto afterUnload=unload();
        load(shortBands,shortRgb,shortSeconds);
        const auto shortReloaded=allocated();
        const auto afterShortReload=unload();
        load(longBands,longRgb,longSeconds);
        const auto longReloaded=allocated();
        const auto afterLongReload=unload();
        const bool released=shortLoaded==shortReloaded&&afterUnload==0
            &&afterShortReload==0&&afterLongReload==0&&longLoaded==longReloaded;
        passed&=released;
        memory.add(syzygy::object({{"cycle",cycle+1},{"longLoadedBytes",longLoaded},
            {"shortLoadedBytes",shortLoaded},{"afterUnloadBytes",afterUnload},
            {"shortReloadedBytes",shortReloaded},{"afterShortReloadBytes",afterShortReload},
            {"longReloadedBytes",longReloaded},{"afterLongReloadBytes",afterLongReload},
            {"pass",released}}));
    }
    // Moving main views must render directly instead of rebuilding a software
    // raster every frame. A stationary view builds once and then reuses the
    // cache, so overlay and beatgrid edits stay on the cheap blit path.
    syzygy::Waveform policyWave;
    policyWave.setBounds(0,0,421,207);
    policyWave.setWaveData(bands,std::vector<unsigned char>{},20);
    policyWave.directWhileMoving=true;
    policyWave.position=8.65;
    render(policyWave,1.f);const auto policyFirst=policyWave.rasterBuildCount();
    render(policyWave,1.f);const auto policySecond=policyWave.rasterBuildCount();
    render(policyWave,1.f);const auto policyThird=policyWave.rasterBuildCount();
    policyWave.position+=.05;
    render(policyWave,1.f);const auto policyMoving=policyWave.rasterBuildCount();
    render(policyWave,1.f);const auto policySettled=policyWave.rasterBuildCount();
    const bool movingPolicy=policyFirst==0&&policySecond==1&&policyThird==1
        &&policyMoving==1&&policySettled==2;
    passed&=movingPolicy;
    auto policyReport=syzygy::object({{"firstDirectBuilds",static_cast<juce::int64>(policyFirst)},
        {"stationaryBuilds",static_cast<juce::int64>(policySecond)},
        {"stationaryReuse",static_cast<juce::int64>(policyThird)},
        {"movingBuilds",static_cast<juce::int64>(policyMoving)},
        {"settledBuilds",static_cast<juce::int64>(policySettled)},
        {"pass",movingPolicy}});
    // Paused cache across the bounded-raster limit: growing past 4M physical
    // pixels must release the old image, and shrinking back must rebuild it.
    syzygy::Waveform limitWave;
    limitWave.setBounds(0,0,421,207);
    limitWave.setWaveData(bands,std::vector<unsigned char>{},20);
    limitWave.directWhileMoving=true;
    limitWave.position=8.65;
    render(limitWave,1.f);render(limitWave,1.f);
    const auto limitBuilt=limitWave.rasterBytes();
    const auto limitBuilds=limitWave.rasterBuildCount();
    limitWave.setSize(3000,1400);
    render(limitWave,1.f);
    const auto limitOversized=limitWave.rasterBytes();
    const auto limitOversizedBuilds=limitWave.rasterBuildCount();
    limitWave.setSize(421,207);
    render(limitWave,1.f);render(limitWave,1.f);
    const auto limitRestored=limitWave.rasterBytes();
    const auto limitRestoredBuilds=limitWave.rasterBuildCount();
    const auto limitCached=render(limitWave,1.f);
    limitWave.rasterEnabled=false;const auto limitDirect=render(limitWave,1.f);limitWave.rasterEnabled=true;
    int limitError=0;
    for(int y=0;y<limitCached.getHeight();++y)for(int x=0;x<limitCached.getWidth();++x){
        const auto a=limitCached.getPixelAt(x,y),b=limitDirect.getPixelAt(x,y);
        limitError=jmax(limitError,jmax(std::abs(a.getRed()-b.getRed()),
            jmax(std::abs(a.getGreen()-b.getGreen()),std::abs(a.getBlue()-b.getBlue()))));
    }
    const bool limitOk=limitBuilt>0&&limitOversized==0&&limitRestored>0
        &&limitOversizedBuilds==limitBuilds&&limitRestoredBuilds>limitOversizedBuilds
        &&limitError==0;
    passed&=limitOk;
    auto limitReport=syzygy::object({{"builtBytes",static_cast<juce::int64>(limitBuilt)},
        {"oversizedBytes",static_cast<juce::int64>(limitOversized)},
        {"restoredBytes",static_cast<juce::int64>(limitRestored)},
        {"buildsBefore",static_cast<juce::int64>(limitBuilds)},
        {"buildsOversized",static_cast<juce::int64>(limitOversizedBuilds)},
        {"buildsRestored",static_cast<juce::int64>(limitRestoredBuilds)},
        {"restoredMaximumChannelError",limitError},{"pass",limitOk}});
    // Section-marker overlay: synthetic sample ranges and short labels on four
    // decks (main + overview). Markers paint after the cached wave layer and
    // are never part of the raster.
    std::array<syzygy::Waveform,8> sectionViews;
    std::vector<syzygy::Waveform::Section> sectionData;
    const std::array<const char*,6> sectionLabels{"Intro","Verse","Drop","Break","Build","Outro"};
    for(int i=0;i<12;++i)
        sectionData.push_back({i*48000.0,(i+1)*48000.0-2400.0,sectionLabels[static_cast<size_t>(i)%sectionLabels.size()]});
    for(size_t i=0;i<sectionViews.size();++i){
        auto& view=sectionViews[i];
        view.setBounds(0,0,421,(i%2)?37:207);
        view.overview=(i%2)!=0;
        view.position=8.65;view.bpm=123.47;view.firstBeat=.137;
        view.setWaveData(bands,std::vector<unsigned char>{},20);
        view.setSections(sectionData,48000);
        view.setSectionsEnabled(false);
        render(view,1.f);render(view,1.f);
    }
    syzygy::Waveform baselineMain,baselineOverview;
    baselineMain.setBounds(0,0,421,207);baselineMain.position=8.65;baselineMain.bpm=123.47;baselineMain.firstBeat=.137;
    baselineMain.setWaveData(bands,std::vector<unsigned char>{},20);
    baselineOverview.setBounds(0,0,421,37);baselineOverview.overview=true;baselineOverview.position=8.65;
    baselineOverview.setWaveData(bands,std::vector<unsigned char>{},20);
    render(baselineMain,1.f);render(baselineMain,1.f);render(baselineOverview,1.f);render(baselineOverview,1.f);
    const auto imageDiff=[](const Image& first,const Image& second,int& changed){
        int maximum=0;changed=0;
        if(first.getWidth()!=second.getWidth()||first.getHeight()!=second.getHeight())return 255;
        for(int y=0;y<first.getHeight();++y)for(int x=0;x<first.getWidth();++x){
            const auto a=first.getPixelAt(x,y),b=second.getPixelAt(x,y);
            const int error=jmax(std::abs(a.getRed()-b.getRed()),jmax(std::abs(a.getGreen()-b.getGreen()),std::abs(a.getBlue()-b.getBlue())));
            maximum=jmax(maximum,error);changed+=error!=0;
        }
        return maximum;
    };
    std::array<Image,8> offImages,onImages;
    for(size_t i=0;i<sectionViews.size();++i)offImages[i]=render(sectionViews[i],1.f);
    const auto sectionBuildsBefore=sectionViews[0].rasterBuildCount();
    for(size_t i=0;i<sectionViews.size();++i){sectionViews[i].setSectionsEnabled(true);onImages[i]=render(sectionViews[i],1.f);}
    int baselineError=0,enabledChanges=0;
    for(size_t i=0;i<sectionViews.size();++i){
        int changed=0;
        baselineError=jmax(baselineError,imageDiff(offImages[i],i%2?render(baselineOverview,1.f):render(baselineMain,1.f),changed));
        int onChanged=0;imageDiff(offImages[i],onImages[i],onChanged);enabledChanges+=onChanged;
    }
    const auto sectionBuildsAfter=sectionViews[0].rasterBuildCount();
    const auto sectionBuildsBeforeEdit=sectionViews[0].rasterBuildCount();
    auto editedSections=sectionData;
    editedSections[0].label="Edited";
    editedSections[0].endSample+=4800;
    for(auto& view:sectionViews){view.setSections(editedSections,48000);view.setSectionsEnabled(true);render(view,1.f);}
    const auto sectionBuildsAfterEdit=sectionViews[0].rasterBuildCount();
    juce::int64 sectionVectorBytes=0,rasterBytesOn=0;
    for(const auto& view:sectionViews){sectionVectorBytes+=static_cast<juce::int64>(view.sectionBytes());rasterBytesOn+=static_cast<juce::int64>(view.rasterBytes());}
    const auto measurePaint=[&](bool enabled){
        juce::int64 totalMicros=0;int frames=0;
        for(auto& view:sectionViews){
            view.setSectionsEnabled(enabled);
            Image image(Image::RGB,view.getWidth(),view.getHeight(),true,SoftwareImageType());
            Graphics graphics(image);
            for(int n=0;n<20;++n){const auto began=Time::getMillisecondCounterHiRes();view.paint(graphics);totalMicros+=static_cast<juce::int64>((Time::getMillisecondCounterHiRes()-began)*1000.0);++frames;}
        }
        return frames?static_cast<double>(totalMicros)/frames/1000.0:0.0;
    };
    const auto offPaintMs=measurePaint(false);
    const auto onPaintMs=measurePaint(true);
    const bool sectionPass=baselineError==0&&enabledChanges>0&&sectionBuildsAfter==sectionBuildsBefore
        &&sectionBuildsAfterEdit==sectionBuildsBeforeEdit;
    passed&=sectionPass;
    auto sectionReport=syzygy::object({{"decks",4},{"views",static_cast<int>(sectionViews.size())},{"sections",static_cast<int>(sectionData.size())},
        {"offFrameMs",offPaintMs},{"onFrameMs",onPaintMs},{"overheadMs",onPaintMs-offPaintMs},
        {"baselineMaximumChannelError",baselineError},{"enabledChangedPixels",enabledChanges},
        {"rasterBuildsBeforeSections",static_cast<juce::int64>(sectionBuildsBefore)},
        {"rasterBuildsAfterSections",static_cast<juce::int64>(sectionBuildsAfter)},
        {"rasterBuildsBeforeEdit",static_cast<juce::int64>(sectionBuildsBeforeEdit)},
        {"rasterBuildsAfterEdit",static_cast<juce::int64>(sectionBuildsAfterEdit)},
        {"sectionVectorBytes",sectionVectorBytes},{"rasterBytes",rasterBytesOn},{"pass",sectionPass}});
    return syzygy::object({{"waveformCapacityCycles",memory},{"sectionMarkers",sectionReport},
        {"compactPlaceholder",syzygy::object({{"showsDropHint",showsDropHint},{"showsStatus",showsStatus},{"quietOverview",quietOverview}})},
        {"rasterPolicy",policyReport},{"rasterLimit",limitReport},
        {"status",passed?"PASS":"FAIL"},{"rows",rows},{"scope","Original path geometry versus rasterized waveform on software image targets at 1x/1.25x/1.5x/2x; band/RGB, overlays, track replacement, resize and unload. No audio device or physical display acceptance."}});
}
