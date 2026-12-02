"""Read-only peer review probes. Builds only into a fresh Codex evidence folder."""
import argparse, hashlib, json, pathlib, subprocess, time

p = argparse.ArgumentParser()
p.add_argument('--peer', type=pathlib.Path, required=True)
p.add_argument('--out', type=pathlib.Path, required=True)
a = p.parse_args()
peer = a.peer.resolve(strict=True)
out = a.out.resolve()
out.mkdir(parents=True, exist_ok=False)
crate = peer / 'native-frontend/rust-dsp-candidate'
source = crate / 'src/lib.rs'
def run(name, cmd):
    start = time.perf_counter()
    r = subprocess.run(list(map(str, cmd)), capture_output=True, text=True, timeout=120)
    (out / (name + '.stdout.txt')).write_text(r.stdout, encoding='utf-8')
    (out / (name + '.stderr.txt')).write_text(r.stderr, encoding='utf-8')
    return dict(exit=r.returncode, seconds=time.perf_counter()-start, stdout=r.stdout)

results = {'scope': 'Independent source/offline review only; no audio devices or peer edits',
           'peerSourceSha256': hashlib.sha256(source.read_bytes()).hexdigest()}
results['unitCompile'] = run('unit-compile', ['rustc', '--edition=2021', '--test', '-O', source, '-o', out/'units.exe'])
if results['unitCompile']['exit']: raise RuntimeError('unit compile failed')
results['units'] = run('units', [out/'units.exe'])
path = json.dumps(source.as_posix())
harness = '''
#[path = SOURCE] mod candidate;
use candidate::{Frame, LinkedGrainEngine, PlanarStereo};
fn main() {
    let left = vec![f32::MAX; 4000];
    let right = vec![-f32::MAX; 4000];
    let pcm = PlanarStereo::new(&left, &right).unwrap();
    let mut e = LinkedGrainEngine::new(48000).unwrap();
    let mut b = [Frame::default(); 1024];
    e.process(&pcm, &mut b);
    println!("finite_accepted_pcm_nonfinite_outputs={}", b.iter().filter(|x| !x.left.is_finite() || !x.right.is_finite()).count());
    // Opposite adjacent finite values expose interpolation subtraction overflow.
    let left: Vec<f32> = (0..4000).map(|i| if i%2==0 {f32::MAX} else {-f32::MAX}).collect();
    let pcm = PlanarStereo::new(&left, &left).unwrap();
    let mut e = LinkedGrainEngine::new(48000).unwrap();
    e.process(&pcm, &mut b);
    println!("alternating_finite_pcm_nonfinite_outputs={}", b.iter().filter(|x| !x.left.is_finite() || !x.right.is_finite()).count());
    for rate in [8000u32, 44100, 48000, 96000, 192000] {
        let left: Vec<f32>=(0..rate as usize*3).map(|n| (n as f32*0.071).sin()*0.7).collect();
        let right: Vec<f32>=left.iter().map(|v| -*v).collect();
        let pcm = PlanarStereo::new(&left, &right).unwrap();
        let mut e = LinkedGrainEngine::new(rate).unwrap();
        let mut frame = [Frame::default();1];
        for _ in 0..rate/4 {e.process(&pcm, &mut frame);}
        let mut maximum = 0.0f32;
        let mut nonfinite = 0;
        for n in 0..2000 {
            e.set_stationary_scratch(n%3 != 2);
            let prior=frame[0]; e.process(&pcm, &mut frame);
            maximum=maximum.max((frame[0].left-prior.left).abs()).max((frame[0].right-prior.right).abs());
            nonfinite+=(!frame[0].left.is_finite() || frame[0].left != -frame[0].right) as usize;
        }
        e.set_stationary_scratch(true);
        for _ in 0..rate/100 {e.process(&pcm, &mut frame);}
        println!("hold_rate_{} max_step={} stereo_or_finite_errors={} final_peak={}",rate,maximum,nonfinite,frame[0].left.abs().max(frame[0].right.abs()));
    }
    // Observe four independent decks; not a device callback/deadline acceptance.
    for rate in [48000u32,192000] {
        let left: Vec<f32>=(0..rate as usize*4).map(|n| (n as f32*0.071).sin()*0.15).collect();
        let right: Vec<f32>=(0..rate as usize*4).map(|n| (n as f32*0.113).sin()*0.15).collect();
        let pcm=PlanarStereo::new(&left,&right).unwrap();
        let mut engines: Vec<_>=(0..4).map(|_| LinkedGrainEngine::new(rate).unwrap()).collect();
        for e in &mut engines {e.set_speed(1.2).unwrap();}
        let mut b=[Frame::default();128];let mut times=Vec::new();
        let all=std::time::Instant::now();
        for _ in 0..rate as usize/128 {
            let t=std::time::Instant::now();
            for e in &mut engines {e.process(&pcm,&mut b);}
            times.push(t.elapsed().as_secs_f64()*1000.0);
        }
        let total=all.elapsed().as_secs_f64();times.sort_by(f64::total_cmp);
        println!("four_deck_rate_{} wall_seconds={} block128_p99_ms={} block128_max_ms={} nominal_block_ms={}",rate,total,times[times.len()*99/100],times[times.len()-1],128000.0/rate as f64);
        std::hint::black_box(b);
    }
}
'''.replace('SOURCE', path)
(out/'probe.rs').write_text(harness, encoding='utf-8')
results['probeCompile'] = run('probe-compile', ['rustc','--edition=2021','-O',out/'probe.rs','-o',out/'probe.exe'])
if results['probeCompile']['exit']: raise RuntimeError('probe compile failed')
results['probe'] = run('probe', [out/'probe.exe'])
# A report from the tested candidate must not be relabelled for an unrelated file.
fake = out/'unrelated.exe'
fake.write_bytes(b'Not the measured candidate executable')
results['wrongBinaryPublication'] = run('wrong-binary-publication', ['python',crate/'tools/publish_candidate_evidence.py',
    '--result',peer/'builds/chatgpt-native-preview-r13/rust-candidate-quality-evidence/result.json',
    '--exe',fake,'--out',out/'wrong-binary-report.json'])
results['wrongBinaryPublicationAccepted'] = results['wrongBinaryPublication']['exit']==0
results['scratchFixtureBoundaryAudit'] = {'actualHoldFrame':24064, 'actualReleaseFrame':48128,
    'analyzerCheckedHoldFrame':23808, 'analyzerCheckedReleaseFrame':47872,
    'reason':'CLI applies state when block start >= threshold; analyzer floors threshold/block'}
(out/'result.json').write_text(json.dumps(results,indent=2)+'\n',encoding='utf-8')
print(json.dumps(results,indent=2))
