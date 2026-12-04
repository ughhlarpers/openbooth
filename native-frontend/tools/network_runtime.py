"""Stage the desktop room helper and its runtime dependencies."""
from __future__ import annotations

import base64
import hashlib
import io
import json
import shutil
import tarfile
import tempfile
import urllib.request
from pathlib import Path


def stage_network(source: Path, output: Path, *, native_peer: Path | None) -> None:
    vendor = output / "vendor"
    if native_peer is None and (vendor / "rtc").exists():
        raise ValueError("Choose a clean relay-only build path without a native peer runtime")
    if native_peer is not None:
        scope = Path("node_modules/@node-datachannel")
        expected = {p.name for p in (native_peer / scope).iterdir()}
        leftovers = {p.name for p in (vendor / "rtc" / scope).glob("*")} - expected
        if leftovers:
            raise ValueError("Choose a clean build path when changing the native peer architectures")
    output.mkdir(parents=True, exist_ok=True)
    for name in ("room-client.mjs", "track-transfers.mjs", "native-peer.mjs", "reliable-lane.mjs"):
        shutil.copy2(source / name, output / name)
    shutil.copytree(source / "vendor/ws", vendor / "ws", dirs_exist_ok=True)
    if native_peer is not None:
        shutil.copytree(native_peer, vendor / "rtc", dirs_exist_ok=True)


def prepare_macos_rtc(vendor: Path, cache: Path, architectures: set[str]) -> Path:
    lock = json.loads((vendor / "macos-rtc-lock.json").read_text(encoding="utf-8"))
    if not architectures or not architectures <= lock["archives"].keys():
        raise ValueError("No pinned native peer runtime for the bundled Node architectures")
    cache.mkdir(parents=True, exist_ok=True)
    runtime = cache / ("runtime-" + "-".join(sorted(architectures)))
    for package in ("node-datachannel", "detect-libc"):
        shutil.copytree(vendor / "rtc/node_modules" / package, runtime / "node_modules" / package, dirs_exist_ok=True)
    shutil.copy2(vendor / "rtc/NOTICE.md", runtime / "NOTICE.md")
    shutil.copy2(vendor / "macos-rtc-lock.json", runtime / "macos-rtc-lock.json")
    for arch in sorted(architectures):
        entry = lock["archives"][arch]
        name = entry["package"]
        archive = cache / f'{name}-{lock["version"]}.tgz'
        if archive.exists():
            data = archive.read_bytes()
        else:
            url = f"https://registry.npmjs.org/@node-datachannel/{name}/-/{archive.name}"
            with urllib.request.urlopen(url, timeout=30) as response:
                data = response.read(entry["bytes"] + 1)
        digest = "sha512-" + base64.b64encode(hashlib.sha512(data).digest()).decode("ascii")
        if len(data) != entry["bytes"] or digest != entry["integrity"]:
            raise ValueError(f"Native peer archive failed integrity verification: {archive.name}")
        if not archive.exists():
            with tempfile.NamedTemporaryFile(dir=cache, prefix=archive.name, suffix=".tmp", delete=False) as stream:
                temporary = Path(stream.name)
                try:
                    stream.write(data)
                    stream.close()
                    temporary.replace(archive)
                finally:
                    temporary.unlink(missing_ok=True)
        package = runtime / "node_modules/@node-datachannel" / name
        package.mkdir(parents=True, exist_ok=True)
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as source:
            for filename in ("package.json", "node_datachannel.node"):
                member = source.getmember(f"package/{filename}")
                if not member.isfile():
                    raise ValueError(f"Unexpected native peer package entry: {member.name}")
                with source.extractfile(member) as input_file, (package / filename).open("wb") as output_file:
                    shutil.copyfileobj(input_file, output_file)
    return runtime
