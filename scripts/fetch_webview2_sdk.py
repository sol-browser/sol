"""Acquire the checksum-locked Microsoft WebView2 SDK (protected tabs, docs/codecs.md).

Extracts only the two C++ headers, the static loader library for Windows x64 and
the licence. Sol links the loader statically, so nothing from the package ships
as a separate file; the WebView2 Runtime itself is part of Windows.

The package comes from the local NuGet cache when it is there with the locked
hash, else from nuget.org.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]
MEMBERS = {"build/native/include/WebView2.h": "include/WebView2.h",
           "build/native/include/WebView2EnvironmentOptions.h": "include/WebView2EnvironmentOptions.h",
           "build/native/x64/WebView2LoaderStatic.lib": "x64/WebView2LoaderStatic.lib",
           "LICENSE.txt": "LICENSE.txt"}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def fetch():
    lock = json.loads((ROOT / "cmake/webview2.lock.json").read_text())
    cache = ROOT / ".cache"
    cache.mkdir(exist_ok=True)
    archive = cache / lock["archive"]
    if not archive.exists():
        nuget = Path(os.environ.get("NUGET_PACKAGES", Path.home() / ".nuget/packages"))
        local = nuget / "microsoft.web.webview2" / lock["version"] / lock["archive"]
        if local.exists() and local.stat().st_size == lock["size"] and digest(local) == lock["sha256"]:
            shutil.copyfile(local, archive)
        else:
            partial = archive.with_suffix(".partial")
            with urllib.request.urlopen(lock["url"], timeout=60) as response, partial.open("wb") as out:
                while data := response.read(1024 * 1024):
                    out.write(data)
            os.replace(partial, archive)
    if archive.stat().st_size != lock["size"]:
        raise RuntimeError("WebView2 SDK package size mismatch")
    found = digest(archive)
    if found != lock["sha256"]:
        raise RuntimeError("WebView2 SDK package SHA-256 mismatch")
    destination = ROOT / "third_party/webview2"
    with zipfile.ZipFile(archive) as bundle:
        for member, name in MEMBERS.items():
            target = destination / name
            target.parent.mkdir(parents=True, exist_ok=True)
            data = bundle.read(member)
            if not target.exists() or target.read_bytes() != data:
                target.write_bytes(data)
    (destination / ".archive-sha256").write_text(found + "\n")
    print(destination)


if __name__ == "__main__":
    fetch()
