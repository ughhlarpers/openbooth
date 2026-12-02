# Mixed-platform Internet room acceptance

The private-repository workflow builds and archives the source-only Windows and Apple Silicon apps. Separate hosted runners launch the packaged runtimes, with macOS hosting and Windows joining through the live Syzygy room service. Each probe runs the software audio endpoint with an isolated profile and its own programme recording. The Mac creates a 16-second synthetic stereo WAV and Windows starts playback after the track and its authoritative analysis arrive.

The workflow supports a required carrier of direct or relay. On a pull request it requires direct transfer with the normal client STUN configuration. Both hosts must report the same audio identity, analysis hash and grid, separate private CUE state, and non-silent stereo recordings with exact frame accounting. The sender must report at least the size of the fixture on the required carrier. Both clients must report zero bulk bytes on the other carrier. This counts outbound application bulk traffic, including lane framing and retransmission, separately from connection signaling. The direct route also reports selected candidate types when available without recording addresses.

The comparison uses overlapping native playhead samples mapped into session time. The initial smoketest limit is 50 ms. This is a playhead estimate and makes no claim about DAC timing or audible alignment. A carrier mismatch fails that qualification and keeps both clients running long enough to validate their recordings and report the byte totals.

The private rendezvous artifact expires after one day. Persistent result artifacts contain measurements, executable hashes and synthetic fixture identity. No profile, recording or room code is included in those result artifacts.

For a local rehearsal with two packaged source-only runtimes, run the host and then the guest with `native-frontend/tools/mixed-room-acceptance.py`. Supply separate fresh `--out` directories, the same absolute `--rendezvous` file, and the local room service from `room-test-service.mjs` via `--service`. The `compare` command takes each role's resulting JSON and an output path.
