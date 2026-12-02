"""Stage the desktop room helper and its runtime dependencies."""
import shutil
from pathlib import Path


def stage_network(source: Path, output: Path, *, native_peer: bool) -> None:
    vendor = output / "vendor"
    if not native_peer and (vendor / "rtc").exists():
        raise ValueError("Choose a clean relay-only build path without a native peer runtime")
    output.mkdir(parents=True, exist_ok=True)
    for name in ("room-client.mjs", "track-transfers.mjs", "native-peer.mjs", "reliable-lane.mjs"):
        shutil.copy2(source / name, output / name)
    shutil.copytree(source / "vendor/ws", vendor / "ws", dirs_exist_ok=True)
    if native_peer:
        shutil.copytree(source / "vendor/rtc", vendor / "rtc", dirs_exist_ok=True)
