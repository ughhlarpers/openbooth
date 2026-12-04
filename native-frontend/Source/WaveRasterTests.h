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
    Array<var> overviewPlayheadRows;
    for (const auto scale:{1.f,1.25f,1.5f,2.f}) {
        syzygy::Waveform w;
        w.overview=true;
        w.setSize(420,36);
        w.setWaveData(bands,rgb,20);
        w.loopActive=true;w.loopStart=7;w.loopEnd=9;w.loopInMark=6.5;w.hotCues[0]=7.5;
        w.setPosition(0);
        auto incremental=render(w,scale);
        const auto builds=w.rasterBuildCount();
        int mismatchedPixels=0;
        for (const double next:{.001,.058,7.5,8.,6.5,19.99,20.,0.}) {
            const auto previous=w.overviewPlayheadColumn(w.position);
            w.setPosition(next);
            const auto current=w.overviewPlayheadColumn(w.position);
            if (previous!=current) {
                const auto physicalArea=[&](int column){
                    return (w.overviewPlayheadArea(column).toFloat()*scale).getSmallestIntegerContainer();
                };
                RectangleList<int> dirty(physicalArea(previous));
                dirty.add(physicalArea(current));
                Graphics g(incremental);
                g.reduceClipRegion(dirty);
                g.addTransform(AffineTransform::scale(scale));
                w.paint(g);
            }
            const auto expected=render(w,scale);
            for (int y=0;y<expected.getHeight();++y)
                for (int x=0;x<expected.getWidth();++x)
                    mismatchedPixels+=incremental.getPixelAt(x,y)!=expected.getPixelAt(x,y);
        }
        const bool ok=mismatchedPixels==0&&w.rasterBuildCount()==builds;
        passed&=ok;
        overviewPlayheadRows.add(syzygy::object({{"scale",scale},{"mismatchedPixels",mismatchedPixels},{"pass",ok}}));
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
    Array<var> reducedRows;
    for(const auto scale:{1.f,1.25f,1.5f,2.f})for(bool packed:{false,true}){
        syzygy::Waveform wave;
        wave.setSize(421,207);wave.position=8.65;wave.hotCues[0]=7.5;wave.bpm=120;
        wave.setWaveData(packed?std::vector<unsigned char>{}:bands,packed?rgb:std::vector<unsigned char>{},20);
        const auto full=render(wave,scale);
        const auto fullBytes=wave.rasterBytes();
        wave.setReducedMotionDetail(true);wave.setMoving(true);
        const auto reduced=render(wave,scale);
        const auto reducedBytes=wave.rasterBytes();
        wave.setMoving(false);
        const auto stopped=render(wave,scale);
        int changed=0,restored=0;
        for(int y=0;y<full.getHeight();++y)for(int x=0;x<full.getWidth();++x){
            changed+=full.getPixelAt(x,y)!=reduced.getPixelAt(x,y);
            restored+=full.getPixelAt(x,y)!=stopped.getPixelAt(x,y);
        }
        const int cueX=static_cast<int>(110*scale),cueY=static_cast<int>(2*scale);
        const int headX=static_cast<int>(168*scale),headY=static_cast<int>(5*scale);
        const bool overlayPreserved=full.getPixelAt(cueX,cueY)==reduced.getPixelAt(cueX,cueY)
            &&full.getPixelAt(headX,headY)==reduced.getPixelAt(headX,headY);
        const bool ok=changed>0&&restored==0&&overlayPreserved&&reducedBytes>0&&reducedBytes<fullBytes/3;
        passed&=ok;
        reducedRows.add(syzygy::object({{"scale",scale},{"rgbOnly",packed},{"changedMovingPixels",changed},
            {"stoppedPixelDifferences",restored},{"fullRasterBytes",static_cast<juce::int64>(fullBytes)},
            {"reducedRasterBytes",static_cast<juce::int64>(reducedBytes)},{"overlayPreserved",overlayPreserved},{"pass",ok}}));
    }
    return syzygy::object({{"waveformCapacityCycles",memory},{"overviewPlayhead",overviewPlayheadRows},
        {"compactPlaceholder",syzygy::object({{"showsDropHint",showsDropHint},{"showsStatus",showsStatus},{"quietOverview",quietOverview}})},
        {"rasterPolicy",policyReport},{"rasterLimit",limitReport},{"reducedMotion",reducedRows},
        {"status",passed?"PASS":"FAIL"},{"rows",rows},{"scope","Original path geometry versus rasterized waveform on software image targets at 1x/1.25x/1.5x/2x; band/RGB, overlays, track replacement, resize and unload. No audio device or physical display acceptance."}});
}
