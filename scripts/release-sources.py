"""Collect native build inputs and check the release source ZIP before publishing."""

import argparse
import hashlib
import http.client
import json
from pathlib import Path
import re
import subprocess
import tarfile
import zipfile
import tempfile
import urllib.request
import time

# These DLLs come from the Qt SDK, outside the vcpkg manifests.
QT_VERSION = "6.10.2"
QT_MODULES = {
    "qtbase": "aeb78d29291a2b5fd53cb55950f8f5065b4978c25fb1d77f627d695ab9adf21e",
    "qtdeclarative": "a249914ff66cdcdbf0df8b5ffad997a2ee6dce01cc17d43c6cc56fdc1d0f4b0f",
    "qtsvg": "f07ff80f38caf235187200345392ca7479445ddf49a36c3694cd52a735dad6e1",
}


def qt_sources(directory):
    release = QT_VERSION.rsplit(".", 1)[0]
    base = f"/archive/qt/{release}/{QT_VERSION}/submodules/"
    result = []
    for module, expected in QT_MODULES.items():
        name = f"{module}-everywhere-src-{QT_VERSION}.tar.xz"
        path = directory / name
        for attempt, host in enumerate(("download.qt.io", "master.qt.io", "download.qt.io")):
            url = f"https://{host}{base}{name}"
            try:
                with urllib.request.urlopen(url, timeout=90) as response, path.open("wb") as out:
                    digest = hashlib.sha256()
                    for chunk in iter(lambda: response.read(1024 * 1024), b""):
                        digest.update(chunk)
                        out.write(chunk)
                if digest.hexdigest() != expected:
                    raise OSError(f"SHA-256 mismatch for {name}")
                break
            except (OSError, http.client.HTTPException):
                if attempt == 2:
                    raise
                time.sleep(2 ** attempt)
        result.append({"module": module, "version": QT_VERSION, "url": url,
                       "sha256": expected, "archive": "sources/qt/" + name})
    return result


def resource_id(resource, port):
    for checksum in resource.get("checksums", []):
        if checksum["algorithm"] == "SHA512":
            digest = checksum["checksumValue"].lower()
            if re.fullmatch("[0-9a-f]{128}", digest):
                return {"sha512": digest}
    # vcpkg_from_git records the commit rather than a digest of the local tarball.
    match = re.fullmatch(r"git\+.+@([0-9a-f]{40})", resource["downloadLocation"])
    if match:
        return {"commit": match[1]}
    raise ValueError(f"{port}: unsupported source identifier for {resource['name']}")


def collect(prefix, uhdr, output):
    target = prefix.name
    sources = []
    # Start from the installation receipts so a missing SPDX file is an error.
    receipts = prefix.parent / "vcpkg" / "info"
    for receipt in sorted(receipts.glob(f"*_{target}.list")):
        name = receipt.name.split("_", 1)[0]
        if name.startswith(("vcpkg-cmake", "vcpkg-tool-")):
            continue
        spdx = prefix / "share" / name / "vcpkg.spdx.json"
        packages = json.loads(spdx.read_bytes())["packages"]
        port = next((p for p in packages if p["SPDXID"] == "SPDXRef-port"), None)
        resources = [p for p in packages if p["SPDXID"].startswith("SPDXRef-resource-")]
        if not port or port["name"] != name or not resources:
            raise ValueError(f"{target}/{name}: missing port or source metadata in {spdx}")
        for resource in resources:
            sources.append({"port": name, "version": port["versionInfo"],
                            "url": resource["downloadLocation"], **resource_id(resource, name)})
    if not sources:
        raise ValueError(f"No installed native dependencies found for {prefix}")
    if not (uhdr / ".git").exists():
        raise ValueError(f"Missing libultrahdr checkout at {uhdr}")
    revision = subprocess.check_output(["git", "-C", uhdr, "rev-parse", "HEAD"], text=True).strip()
    output.write_text(json.dumps({"target": target, "libultrahdr": revision, "sources": sources},
                                 indent=2) + "\n", encoding="utf-8")
    print(f"{target}: {len(sources)} vcpkg source references and libultrahdr {revision}")


def git_revision(archive, entry):
    with archive.open(entry) as stream, tarfile.open(fileobj=stream, mode="r|*") as tar:
        return tar.pax_headers.get("comment")


def verify(path, windows, android):
    builds = {}
    for target, manifest in (("x64-windows", windows), ("arm64-android-hdr", android)):
        build = json.loads(manifest.read_bytes())
        if build["target"] != target or not build["sources"]:
            raise ValueError(f"Invalid manifest for {target}: {manifest}")
        builds[target] = build

    expected = {r.get("sha512") or r["commit"] for b in builds.values() for r in b["sources"]}
    index = {}
    errors = []
    with zipfile.ZipFile(path) as archive:
        names = archive.namelist()
        if len(set(names)) != len(names) or "sources/manifest.json" in names or any(n.startswith("sources/qt/") for n in names):
            raise ValueError("Duplicate ZIP entries or existing source manifest")
        for entry in names:
            if not entry.startswith("sources/downloads/") or entry.endswith("/"):
                continue
            with archive.open(entry) as stream:
                key = hashlib.file_digest(stream, "sha512").hexdigest()
            if key not in expected:
                try:
                    key = git_revision(archive, entry)
                except (tarfile.TarError, EOFError):
                    key = None
            if key in expected:
                index[key] = entry
            else:
                errors.append(f"Unrecognized source archive: {entry}")

        uhdr = git_revision(archive, "sources/libultrahdr.tar.gz")
        for target, build in builds.items():
            if build["libultrahdr"] != uhdr:
                errors.append(f"{target}: expected libultrahdr {build['libultrahdr']}, found {uhdr}")
            for source in build["sources"]:
                key = source.get("sha512") or source["commit"]
                if key not in index:
                    errors.append(f"{target}: missing or mismatched {source['port']} "
                                  f"{source['version']} ({source['url']}, expected {key})")
                else:
                    source["archive"] = index[key]
    if errors:
        raise ValueError("\n".join(errors))
    with tempfile.TemporaryDirectory() as temp:
        qt = qt_sources(Path(temp))
        builds["x64-windows"]["qt"] = qt
        with zipfile.ZipFile(path, "a") as archive:
            for source in qt:
                archive.write(Path(temp) / Path(source["archive"]).name, source["archive"])
            archive.writestr("sources/manifest.json", json.dumps(builds, indent=2) + "\n",
                             compress_type=zipfile.ZIP_DEFLATED)
    print(f"Verified {len(index)} distinct vcpkg archives and libultrahdr for both builds.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    record = commands.add_parser("collect")
    record.add_argument("prefix", type=Path)
    record.add_argument("uhdr", type=Path)
    record.add_argument("output", type=Path)
    check = commands.add_parser("verify")
    check.add_argument("archive", type=Path)
    check.add_argument("windows", type=Path)
    check.add_argument("android", type=Path)
    args = parser.parse_args()
    try:
        if args.action == "collect":
            collect(args.prefix, args.uhdr, args.output)
        else:
            verify(args.archive, args.windows, args.android)
    except (OSError, http.client.HTTPException, ValueError, KeyError, zipfile.BadZipFile, tarfile.TarError) as exc:
        parser.exit(1, f"Release source check failed: {exc}\n")
