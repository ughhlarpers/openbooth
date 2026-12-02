"""Compare editable paused platter gestures with the shipped engine's finite command renderer."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import traceback

import numpy as np

ENGINE_SHA = "b51973375012e3370bdcbfa638c4898dae86e36ec43b34300fbaad1d1e2f368f"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def invoke(command, directory, stem):
    process = subprocess.run([str(arg) for arg in command], capture_output=True, timeout=45)
    (directory / (stem + ".stdout")).write_bytes(process.stdout)
    (directory / (stem + ".stderr")).write_bytes(process.stderr)
    if process.returncode:
        raise RuntimeError(f"{stem} exited {process.returncode}: {process.stderr.decode(errors='replace')}")
    return process.stdout


def gesture(start, end, value, scratch, *, dead=False, refresh=True):
    frames = range(start, end, 1024) if refresh else [start]
    return [(frame, True, scratch, value, False) for frame in frames] + [(end, False, scratch, 0., dead)]


def scenarios():
    start, end = 24576, 49152
    for cdj in (False, True):
        for scratch in (False, True):
            for hand in (-.75, 0., .75):
                yield dict(name=f"{'cdj' if cdj else 'vinyl'}-{'top' if scratch else 'rim'}-{hand}",
                           cdj=cdj, events=gesture(start, end, hand, scratch),
                           stationary=(start,end) if ((not cdj and not scratch) or (scratch and hand==0)) else None)
    yield dict(name="cdj-loop-reverse", cdj=True, loop=(1., 1.233),
               events=gesture(start, end, -1.25, False), position=1.5)
    yield dict(name="vinyl-loop-forward", cdj=False, loop=(1., 1.233),
               events=gesture(start, end, 1., True), position=1.18)
    yield dict(name="cdj-start-boundary", cdj=True, events=gesture(start, end, -3., False), position=.03)
    yield dict(name="vinyl-end-boundary", cdj=False, events=gesture(start, end, 2., True), position=5.99)
    yield dict(name="vinyl-stale-hand", cdj=False, events=gesture(start, end, .8, True, refresh=False))
    yield dict(name="cdj-one-block", cdj=True, events=gesture(start, start+128, -1., False, dead=True))
    yield dict(name="vinyl-change-direction", cdj=False, track=44100, rate=48000,
               events=[(start,True,True,1.,False),(start+1024,True,True,-1.,False),(end,False,True,0.,True)])
    yield dict(name="cdj-stale-hand", cdj=True, track=48000, rate=44100, events=gesture(start,end,.8,False,refresh=False))
    yield dict(name="cdj-high-rate", cdj=True, track=96000, rate=96000, events=gesture(start,end,1.1,False))
    yield dict(name="vinyl-retouch-during-release", cdj=False,
               events=gesture(start,end,.75,True)+gesture(end+256,end+4096,-.5,True))
    yield dict(name="cdj-top-to-rim", cdj=True, events=[
        (start,True,True,.75,False),(start+1024,True,False,-.65,False),(end,False,False,0.,False)])
    yield dict(name="cdj-rim-to-top", cdj=True, events=[
        (start,True,False,-.7,False),(start+1024,True,True,.65,False),(end,False,True,0.,False)])


def run_case(case, folder, exe, engine, row):
    track = case.get("track", 24000)
    rate = case.get("rate", 48000)
    frames = 3*rate
    position = case.get("position", 1.)
    loop_start, loop_end = case.get("loop", (0., 0.))
    src_time = np.arange(track*6, dtype=np.float64)/track
    # A nonzero sample at rest exposes a held head leaking DC into the programme.
    source = np.stack((.07+.35*np.sin(2*np.pi*223*src_time)*np.exp(-9*(src_time % .37)),
                       -.05+.3*np.cos(2*np.pi*337*src_time)*np.exp(-11*((src_time+.04) % .41)))).astype("<f4")
    planar = folder/"planar.f32"
    interleaved = folder/"stereo.f32"
    source.tofile(planar)
    source.T.copy().tofile(interleaved)
    def event(frame, kind, **values):
        return dict(frame=frame, cmd=dict(t=kind, deck=0, **values))
    events = [event(0,"alloc",id=1,frames=track*6,rate=track),
              event(0,"transport",pos=position,rate=1.2,playing=False,at_ns=0),
              event(0,"jogmode",cdj=case["cdj"])]
    if loop_end:
        events.append(event(0,"loop",active=True,startSec=loop_start,endSec=loop_end))
    controls = folder/"gestures.txt"
    with controls.open("w",encoding="utf-8") as stream:
        for frame,active,scratch,hand,dead in case["events"]:
            events.append(event(frame,"jog",active=active,scratch=scratch,hand=hand,deadStop=dead))
            print(frame,int(active),int(scratch),hand,int(dead),file=stream)
    config = folder/"offline.json"
    config.write_text(json.dumps(dict(rate=rate,channels=2,frames=frames,block=128,
        records=[dict(id=1,rate=track,frames=track*6,channels=2,pcm=str(planar))],events=events)),encoding="utf-8")
    native = folder/"native.f32"
    output = invoke([engine,"--offline",config,native],folder,"native")
    reports = [json.loads(line) for line in output.splitlines()]
    anchors = np.asarray([[s["frame"],s["pos"],s["ctxTime"]] for s in reports if s.get("r")=="anchored"])
    positions = [s for s in reports if s.get("r")=="pos"]
    assert len(anchors)>0 and all(s["playing"] is False for s in positions)
    # The native deck reports periodically while moving. A one-block touch
    # ends before its first position report and still emits an exact anchor.
    if case["name"]!="cdj-one-block":
        assert positions
    invoke([exe,"--paused-platter",folder/"owned",interleaved,track,rate,1.2,position,loop_start,loop_end,
            int(case["cdj"]),controls],folder,"owned")
    raw = np.fromfile(native,dtype="<f4").reshape(-1,2)
    assert raw.shape==(frames,2) and np.isfinite(raw).all()
    for mode in ("left","stereo"):
        stem = folder/"owned"/("nudge-"+mode)
        own = np.fromfile(stem.with_suffix(".f32"),dtype="<f4").reshape(-1,2)
        saved = np.loadtxt(str(stem)+"-anchors.csv",delimiter=",",ndmin=2)
        motion = np.loadtxt(str(stem)+"-motion.csv",delimiter=",",ndmin=2)
        assert own.shape==raw.shape and np.isfinite(own).all()
        row[mode+"AnchorExact"] = np.array_equal(saved,anchors)
        assert row[mode+"AnchorExact"], (case["name"], saved.tolist(), anchors.tolist())
        indices = [s["frame"]//128 for s in positions]
        observed = motion[indices]
        assert all(observed[i,0]==min(s["frame"]+128,frames) for i,s in enumerate(positions))
        row[mode+"PositionError"] = float(np.max(np.abs(observed[:,1]-[s["rawPos"] for s in positions]))) if positions else 0.
        assert row[mode+"PositionError"] < 1e-11, (case["name"],mode,row[mode+"PositionError"])
        error = float(np.max(np.abs(own.astype(float)-raw.astype(float))))
        row[mode+"MaxError"]=error
        row[mode+"ByteExact"] = native.read_bytes()==stem.with_suffix(".f32").read_bytes()
        if mode=="left":
            assert error<=1e-6, (case["name"],"native reference PCM",error)
        else:
            # The corrected sample path fades a parked direct read head to zero.
            # Every case must return to the native paused output after landing.
            after = int(anchors[-1,0])+128
            assert np.array_equal(raw[after:],own[after:]), (case["name"],"post-anchor audio")
            expected = raw.astype(np.float64)
            if case.get("stationary"):
                start,end = case["stationary"]
                count = np.arange(1,end-start+1)
                gain = np.maximum(0.,1-count/(.002*rate))
                expected[start:end] *= gain[:,None]
                held = slice(start+1024,end)
                row["nativeHeldPeak"] = float(np.max(np.abs(raw[held])))
                row["correctedHeldPeak"] = float(np.max(np.abs(own[held])))
                assert row["nativeHeldPeak"]>.01 and row["correctedHeldPeak"]==0
            row["correctedExpectedMaxError"] = float(np.max(np.abs(own.astype(float)-expected)))
            assert row["correctedExpectedMaxError"]<=1e-6,(case["name"],"corrected PCM",row["correctedExpectedMaxError"])
    row.update(status="PASS",positions=len(positions),anchors=anchors.tolist(),nativeSha256=digest(native))


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ("exe","engine","out"):
        parser.add_argument("--"+name,type=Path,required=True)
    args=parser.parse_args()
    engine=args.engine.resolve(strict=True)
    exe=args.exe.resolve(strict=True)
    assert digest(engine)==ENGINE_SHA
    out=args.out.resolve()
    out.mkdir(parents=True,exist_ok=False)
    result=dict(status="FAIL",nativeSha256=ENGINE_SHA,exeSha256=digest(exe),rows=[],
                scope="Real native --offline commands against an editable renderer driven with resolved quantum events. No audio device.")
    try:
        for case in scenarios():
            folder=out/case["name"]
            folder.mkdir()
            row=dict(name=case["name"],status="FAIL")
            result["rows"].append(row)
            run_case(case,folder,exe,engine,row)
        result["status"]="PASS"
    except Exception as error:
        result.update(error=repr(error),traceback=traceback.format_exc())
        raise
    finally:
        (out/"result.json").write_text(json.dumps(result,indent=2)+"\n",encoding="utf-8")
    print("PASS", len(result["rows"]), "paused platter scenarios")


if __name__=="__main__":
    main()

