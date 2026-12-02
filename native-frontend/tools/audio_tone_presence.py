"""Short-window tone presence checks, independent of whole-capture phase."""
import math

def tone_presence(samples, frequencies=(220,660,1100), rate=48000):
    if not samples or not all(math.isfinite(x) for x in samples):
        raise ValueError('Empty or nonfinite programme samples')
    scores={hz:0. for hz in frequencies};minimum=float('inf');count=0
    # A loop/correction can change phase without silencing its tone. Sum local
    # magnitudes rather than allowing distant phases to cancel in one DFT bin.
    for start in range(0,len(samples),2400):
        block=samples[start:start+2400]
        if len(block)<480:continue
        minimum=min(minimum,math.sqrt(sum(x*x for x in block)/len(block)));count+=1
        for hz in frequencies:
            re=sum(x*math.cos(2*math.pi*hz*i/rate) for i,x in enumerate(block))
            im=sum(x*math.sin(2*math.pi*hz*i/rate) for i,x in enumerate(block))
            scores[hz]+=math.hypot(re,im)/len(block)
    if not count:raise ValueError('Programme capture is too short')
    return dict(scores={hz:value/count for hz,value in scores.items()},minimumWindowRMS=minimum,windows=count)

def present(result,wanted):
    scores=result['scores']
    return result['minimumWindowRMS']>.02 and scores[wanted]>.02 and scores[wanted]>10*max(value for hz,value in scores.items() if hz!=wanted)

if __name__=='__main__':
    import json,pathlib,sys
    tone=lambda hz,flip=False:[.18*math.sin(2*math.pi*hz*i/48000)*(1 if not flip or i<12000 else -1) for i in range(24000)]
    positive=tone_presence(tone(660,True));assert present(positive,660)
    assert not present(tone_presence(tone(220)),660)
    assert not present(tone_presence([0.]*24000),660)
    gap=tone(660);gap[6000:12000]=[0.]*6000;assert not present(tone_presence(gap),660)
    mixed=tone(660);mixed[12000:]=tone(220)[12000:];assert not present(tone_presence(mixed),660)
    try:tone_presence([float('nan')]*2400);raise AssertionError('NaN accepted')
    except ValueError:pass
    pathlib.Path(sys.argv[1]).write_text(json.dumps(dict(status='PASS',checks=6,phaseReversal=positive,scope='Pure detector positive and negative controls; not audio fidelity or latency'),indent=2))
