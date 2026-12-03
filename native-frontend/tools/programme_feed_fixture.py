"""Decode a bounded sample from a test-owned programme feed."""
import subprocess
from urllib.parse import urlsplit


def capture_stereo_pcm(ffmpeg, url, destination, creationflags=0, *, seconds=1):
    endpoint = urlsplit(url)
    if endpoint.scheme != "http" or endpoint.hostname != "127.0.0.1" or not endpoint.port:
        raise ValueError("Programme fixture requires a loopback HTTP feed")
    log_path = destination.with_suffix(".ffmpeg.log")
    with log_path.open("wb") as log:
        run = subprocess.run(
            [str(ffmpeg), "-nostdin", "-hide_banner", "-loglevel", "error",
             "-probesize", "32", "-analyzeduration", "0", "-i", url, "-t", str(seconds),
             "-map", "0:a:0", "-c:a", "pcm_f32le", "-f", "f32le", str(destination)],
            stdout=subprocess.DEVNULL, stderr=log, creationflags=creationflags, timeout=10,
        )
    if run.returncode:
        raise RuntimeError(f"Programme receiver failed. See {log_path.name}")
    expected_frames = round(seconds * 48000)
    frames, partial = divmod(destination.stat().st_size, 8)
    if frames != expected_frames or partial:
        raise RuntimeError(f"Expected {expected_frames} stereo frames, received {frames} complete frames")
