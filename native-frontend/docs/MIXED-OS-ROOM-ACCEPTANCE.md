# Mixed-platform Internet room acceptance

The private-repository workflow builds and archives the source-only Windows and Apple Silicon apps. Separate hosted runners launch the packaged runtimes, with macOS hosting and Windows joining through the live Syzygy room service. Each probe runs the software audio endpoint with an isolated profile and its own programme recording. The Mac creates a synthetic stereo WAV and Windows starts playback after the track and its authoritative analysis arrive.

Pull request runs use the normal direct-preferred policy and record the carrier that actually sends the track. Manual runs can require direct or relay and zero bulk bytes on the other carrier. Both hosts must report the same audio identity, analysis hash and grid, separate private CUE state, and non-silent stereo recordings with exact frame accounting. The sender must account for at least the size of the fixture in bulk traffic. This includes lane framing and retransmission. The direct route also reports selected candidate types when available without recording addresses.

The comparison uses overlapping native playhead samples mapped into session time. The initial smoketest limit is 50 ms. This is a playhead estimate and makes no claim about DAC timing or audible alignment. A carrier mismatch fails that qualification and keeps both clients running long enough to validate their recordings and report the byte totals.

With `--recover`, a 24-second fixture leaves time for Windows to reconnect during playback and for the Mac to hand room authority to Windows. Fader changes on the empty fourth deck confirm two-way shared state before and after the handoff. The roles verify track identity, local CUE and native playback after recovery. Both completed WAVs must contain programme in every complete 200 ms window between the last playback sample before reconnect and the first one after handoff. The comparison publishes alignment and observed carriers for the new authority. Playback can recover on the application relay while a new direct path is negotiated.

With `--succession`, the fixture lasts 48 seconds. After the handoff, Windows disconnects from the room without assigning a successor. The Mac must become authority automatically after the service's reconnect grace period. The test checks its track and mixer state, continued playhead progress, and programme energy in every complete 200 ms window across the departure and promotion.

The private rendezvous artifact expires after one day. Persistent result artifacts contain measurements, executable hashes and synthetic fixture identity. No profile, recording or room code is included in those result artifacts.

For a local rehearsal with two packaged source-only runtimes, run the host and then the guest with `native-frontend/tools/mixed-room-acceptance.py`. Supply separate fresh `--out` directories, the same absolute `--rendezvous` file, and the local room service from `room-test-service.mjs` via `--service`. The `compare` command takes each role's resulting JSON and an output path.

On one workstation, the `pair` command starts both roles from one packaged executable. For a smoke test through the public service, use `pair --exe <executable> --out <new output folder> --path relay --recover`. Both programme files and each role's report stay in the output folder. The rendezvous file is temporary. A same-workstation result checks the service and the selected carrier from that workstation. Separate-network acceptance still requires the host and guest commands on separate endpoints.

## Delayed loopback from a source checkout

Run `delayed-relay --exe <executable> --out <new output folder>` for a controlled loopback rehearsal. It starts and stops its own relay, adds 75 ms with deterministic variation of up to 20 ms in each direction to relayed peer messages and bulk packets, and captures relay counters alongside the playback checks. Room creation and the operating system network path keep their ordinary loopback behavior. For a control, run `pair --service <local service URL> --exe <executable> --out <new output folder> --path relay --recover` against an ordinary `room-test-service.mjs` instance. The reports include sampled RTT, jitter, control lateness, load-to-ready time, outbound bulk bytes and playhead alignment. Keep these results separate from measurements across two networks.

Run `quantized-hot-acceptance.py --source-software --delayed-relay --exe <executable> --out <new output folder>` to check shared quantized Cue, hot-loop entry and exit on the same delayed fixture. The landing estimate projects the first fresh native position sample back to the resolved cue target and compares it with the authored session deadline. Programme recordings independently check for silence before launch and the expected tones after the actions. Mixer-control lateness is reported separately by the room probe. Use `--source-software` without `--delayed-relay` for the control.

Run `shared-mixer-acceptance.py --source-software --delayed-relay --exe <executable> --out <new output folder>` to measure mixer events in the fixture's completed WAVs. Both booths receive a common future start before playback. The test aligns the recordings at that track onset and compares mute and restore transitions in five-millisecond blocks. It verifies that a fader mute made during reconnect is repaired and that both recordings resume when the returning DJ restores the level. These measurements show the relative programme response in software, independent of device output and the session's cumulative control counter.

## Two Windows PCs on separate networks

Extract the same Windows source-engine preview on each PC and open PowerShell in each extraction folder. The script is included under `tools` and needs Python 3. It makes a fresh test profile and uses synthetic audio with software output.

Prepare both commands before starting. Exchange the printed room code privately and start the guest promptly. The host waits up to 30 seconds for the peer clock and the probe runs for at most 60 seconds. These commands use the configured public service by default.

```powershell
# Host PC
python .\tools\mixed-room-acceptance.py host --exe '.\Syzygy Native Preview.exe' --out .\test-host-relay --path relay --recover

# Guest PC, substituting the code printed by the host
python .\tools\mixed-room-acceptance.py guest --exe '.\Syzygy Native Preview.exe' --out .\test-guest-relay --path relay --recover --room-code ABCDEFGHJK
```

Copy only `test-guest-relay/result.json` to the host's extraction folder, as `guest-relay.json`, and compare the reports.

```powershell
python .\tools\mixed-room-acceptance.py compare --host .\test-host-relay\result.json --guest .\guest-relay.json --out .\relay-result.json --expect-recovery --expect-exe '.\Syzygy Native Preview.exe'
```

The comparison checks that both reports came from the executable in this ZIP. Use fresh output folders and `--path direct` on both PCs for the direct-transfer check. The direct check fails if audio bytes used the relay. Use `--path relay` to qualify relay-only operation. Use `--path auto` to exercise the usual direct-preferred connection and report which routes carried bulk bytes. Report the two network types and the ZIP hash alongside the result. Share each role's result JSON and the combined result JSON. Keep profile and capture files local because they can contain the room code or device details. Use a separate attended run for physical routing, listening, and controller checks.
