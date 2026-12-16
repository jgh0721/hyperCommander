"""Build an unsigned local HyperTag component, or explicitly sign with --sign."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request
import zipfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
LOCK = json.loads((HERE / "source-lock.json").read_text(encoding="utf8"))["sources"]
COMPONENTS = {"Chromaprint": ("Chromaprint", "KissFFT"), "XMPToolkit": ("XMPToolkit", "Expat")}


def unpack(name, cache, output, offline):
    item = LOCK[name]
    archive = cache / (name + "-" + item["sha256"] + ".tar.gz")
    if not archive.exists() and not offline:
        with urllib.request.urlopen(item["url"], timeout=120) as response:
            content = response.read()
        if hashlib.sha256(content).hexdigest() != item["sha256"]:
            raise ValueError(f"download mismatch for {name}")
        archive.write_bytes(content)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != item["sha256"]:
        raise ValueError(f"cache mismatch for {name}")
    with tarfile.open(archive) as source:
        for member in source:
            # Ignore macOS framework links and development-only aliases.
            if not member.isfile():
                continue
            relative = Path(*Path(member.name).parts[1:])
            dest = (output / name / relative).resolve()
            if not dest.is_relative_to(output / name):
                raise ValueError(member.name)
            dest.parent.mkdir(exist_ok=True, parents=True)
            with source.extractfile(member) as data, dest.open("wb") as target:
                shutil.copyfileobj(data, target)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("component", choices=COMPONENTS)
    parser.add_argument("--kit", type=Path, default=Path("D:/Qt/Qt-6.12.1-VC2026-X64-H-MD-2026-11-26"))
    parser.add_argument("--output", type=Path, default=ROOT / "_build/tag-optional")
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--sign", action="store_true")
    parser.add_argument("--package", action="store_true", help="Build a local release candidate from the signed DLL and notices")
    args = parser.parse_args()
    if args.package and not args.sign:
        parser.error("--package requires --sign")
    cache = ROOT / "_build/tag-deps"
    cache.mkdir(parents=True, exist_ok=True)
    out = args.output.resolve() / args.component
    out.mkdir(parents=True, exist_ok=True)
    kit = args.kit / "bin/qt-cmake.bat"
    with tempfile.TemporaryDirectory(dir=cache) as temp:
        sources = Path(temp).resolve()
        for name in COMPONENTS[args.component]:
            unpack(name, cache, sources, args.offline)
            shutil.copyfile(sources / name / LOCK[name]["notice"], out / f"{name}.txt")
        if args.component == "Chromaprint":
            dll = "chromaprint.dll"
            shutil.copyfile(sources / "KissFFT/LICENSES/BSD-3-Clause", out / "BSD-3-Clause.txt")
        else:
            dll = "hc-xmp.dll"
            md5 = (sources / "XMPToolkit/third-party/zuid/interfaces/MD5.cpp").read_text()
            (out / "RSA-MD5.txt").write_text(md5[md5.index("MD5C.C"):md5.index("*/", md5.index("MD5C.C"))])
        build = sources / "b"
        subprocess.run([kit, "-S", HERE / "optional", "-B", build, "-G", "Visual Studio 18 2026",
                        "-A", "x64", "-T", "v145", f"-DSOURCES={sources.as_posix()}",
                        f"-DCOMPONENT={args.component}"], check=True)
        subprocess.run([kit, "--build", build, "--config", "Release", "--", "-m:4", "-nodeReuse:false"], check=True)
        shutil.copyfile(build / "Release" / dll, out / dll)
    if args.sign:
        subprocess.run(["powershell", "-NoProfile", "-File", HERE.parent / "update/Sign-ProductFile.ps1",
                        "-Path", out / dll, "-RelativePath", f"Libs/{args.component}/{dll}"], check=True)
    if args.package:
        # Produce review inputs separately. Never modify the embedded production pins.
        rows = json.loads((HERE / "components.json").read_text(encoding="utf8"))
        record = next(row for row in rows if row["id"] == args.component)
        if record["version"] != LOCK[args.component]["version"] or record["entry"] != dll:
            raise ValueError("component/source-lock mismatch")
        record["files"] = {}
        bundle = out.parent / f"{args.component}-{record['version']}-win-x64.zip"
        with zipfile.ZipFile(bundle, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for name in [dll, *record["notices"]]:
                payload = (out / name).read_bytes()
                if not payload:
                    raise ValueError(f"empty required file {name}")
                archive.writestr(name, payload)
                record["files"][name] = hashlib.sha256(payload).hexdigest()
        record["archive"] = hashlib.sha256(bundle.read_bytes()).hexdigest()
        bundle.with_suffix(".review.json").write_text(json.dumps(record, indent=2), encoding="utf8")
    print(out / dll, hashlib.sha256((out / dll).read_bytes()).hexdigest())


if __name__ == "__main__":
    main()
