"""Opt-in multi-GiB test. Run with the pinned FFmpeg/ffprobe on PATH:
Set HC_TAG_LARGE_TEST=1, then run python large.py path/to/hc_tag_core_tests.exe [mkv webm mp4 fast mov avi ts flac dsf dff]
The current directory must have 10 GiB free. Only one large output exists at a time.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
from struct import pack, unpack_from
import subprocess
import sys
import tempfile
import traceback

# verify.py requires the fixture subdirectories to contain only manifest files.
sys.dont_write_bytecode = True
from generate import TITLE, dsf, dff

GIB = 1 << 30
CASES = "mkv webm mp4 fast mov avi ts flac dsf dff".split()
TAGS = bytes.fromhex("1254c367")
CUES = bytes.fromhex("1c53bb6b")


def run(*args):
    result = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=600)
    if result.returncode:
        raise RuntimeError(result.stdout.decode(errors="replace")[-3000:])
    return result.stdout


def ffmpeg(*args):
    run("ffmpeg", "-v", "error", "-nostdin", *args)


def vint(data, pos, keep_marker=False):
    width = 9 - data[pos].bit_length()
    assert 1 <= width <= 8
    n = int.from_bytes(data[pos:pos + width], "big")
    return (n if keep_marker else n - (1 << (7 * width))), pos + width


def ebml(key, data):
    assert len(data) < 127
    return key + bytes([128 + len(data)]) + data


def void(length):
    assert 3 <= length < 16383
    return b"\xec" + pack(">H", 0x4000 | (length - 3)) + bytes(length - 3)


def tail_tags(path):
    # FFmpeg writes Tags before the clusters. Leave a same-sized Void to preserve
    # all CueClusterPosition values and replace the reserved SeekHead in place.
    with path.open("r+b") as f:
        header = f.read(65536)
        segment = header.index(bytes.fromhex("18538067"))
        size, start = vint(header, segment + 4)
        end = start + size
        assert end == path.stat().st_size and start == segment + 12
        positions = {}
        pos = start
        while pos < end:
            f.seek(pos)
            data = f.read(12)
            _, off = vint(data, 0, True)
            length, body = vint(data, off)
            key = data[:off]
            if key in (bytes.fromhex("1549a966"), bytes.fromhex("1654ae6b"), TAGS, CUES):
                positions[key] = pos
            if key == TAGS:
                tag_len = body + length
            pos += body + length
        assert pos == end and positions[CUES] > 2 * GIB
        old = positions[TAGS]
        assert old + tag_len <= len(header)
        f.seek(old)
        f.write(void(tag_len))
        f.seek(end)
        f.write(header[old:old + tag_len])
        positions[TAGS] = end
        f.seek(segment + 4)
        f.write(pack(">Q", (1 << 56) | (size + tag_len)))
        entries = b"".join(ebml(b"\x4d\xbb", ebml(b"\x53\xab", key) +
                                ebml(b"\x53\xac", pack(">I", pos - start)))
                           for key, pos in positions.items())
        seek = ebml(bytes.fromhex("114d9b74"), entries)
        f.seek(start)
        f.write(seek + void(min(positions.values()) - start - len(seek)))
        return f"Tags={end} Cues={positions[CUES]}"


def check_movie(path):
    with path.open("rb") as f:
        size = path.stat().st_size
        boxes = {}
        while f.tell() < size:
            at = f.tell()
            length, name = unpack_from(">I4s", f.read(8))
            if length == 1:
                length = unpack_from(">Q", f.read(8))[0]
            assert 8 <= length <= size - at
            boxes[name] = at
            if name == b"moov":
                assert length < 16 << 20
                data = f.read(length - 8)
            f.seek(at + length)
        front = boxes[b"moov"] < boxes[b"mdat"]
        assert front == (path.stem == "fast")
        last = None
        if path.suffix == ".mp4":
            pos = data.index(b"co64")
            count = unpack_from(">I", data, pos + 8)[0]
            last = unpack_from(">Q", data, pos + 12 + (count - 1) * 8)[0]
            assert 2**32 <= last < size
        return f"moov={boxes[b'moov']} mdat={boxes[b'mdat']} co64Last={last}"


def check_avi(path):
    with path.open("rb") as f:
        offsets = []
        while f.tell() < path.stat().st_size:
            offsets.append(f.tell())
            name, length, kind = unpack_from("<4sI4s", f.read(12))
            assert name == b"RIFF" and kind == (b"AVI " if len(offsets) == 1 else b"AVIX")
            f.seek(length - 4 + length % 2, 1)
        assert f.tell() == path.stat().st_size and offsets[-1] > 2 * GIB
        return f"RIFF={offsets}"


def dsd(path):
    # Extend the existing mono fixtures in complete 4096-byte channel blocks.
    is_dsf = path.suffix == ".dsf"
    sample, block = dsf() if is_dsf else dff()
    head, tail = sample.split(block)
    n = 3 * GIB
    size = len(head) + n + len(tail)
    header = bytearray(head)
    if is_dsf:
        header[12:28] = pack("<QQ", size, len(head) + n)
        header[64:72] = pack("<Q", n * 8)
        header[-8:] = pack("<Q", n + 12)
    else:
        header[4:12] = pack(">Q", size - 12)
        header[-8:] = pack(">Q", n)
    with path.open("xb") as f:
        f.write(header)
        buf = block * 1024
        for _ in range(n // len(buf)):
            f.write(buf)
        f.write(tail)
        assert f.tell() == size
    return f"DSD={n} id3Chunk={len(head) + n}"


def make(path):
    ext = path.suffix[1:]
    tags = ["-metadata", "title=" + TITLE, "-metadata", "comment=HC tail"]
    if ext in ("dsf", "dff"):
        return dsd(path)
    if ext == "flac":
        ffmpeg("-f", "lavfi", "-i", "anoisesrc=r=192000:seed=123:duration=5100",
               "-sample_fmt", "s32", "-c:a", "flac", "-compression_level", "0", *tags, path)
        return "192000Hz mono 24bit 5100s"
    matroska = ext in ("mkv", "webm")
    seed = path.with_name("seed.webm" if matroska else "seed.mp4")
    codec = (["-c:v", "libvpx", "-deadline", "realtime", "-cpu-used", "8", "-b:v", "55M",
              "-c:a", "libopus"] if matroska else
             ["-c:v", "libx264", "-preset", "ultrafast", "-qp", "12", "-c:a", "aac"])
    ffmpeg("-f", "lavfi", "-i", "color=s=640x360:r=25,noise=alls=100:allf=t:all_seed=17",
           "-f", "lavfi", "-i", "sine=sample_rate=48000", "-t", "1", "-g", "12", *codec, seed)
    target = (4.4 if ext == "mp4" else 2.7) * GIB
    loops = math.ceil(target / seed.stat().st_size)
    args = ["-stream_loop", str(loops - 1), "-i", seed]
    if matroska:
        sub = path.with_suffix(".vtt")
        sub.write_text("WEBVTT\n\n00:00:00.200 --> 00:00:00.800\nSample\n", encoding="ascii")
        args += ["-i", sub, "-map", "0:v", "-map", "0:a", "-map", "0:a", "-map", "1:s",
                 "-metadata:s:a:0", "language=eng", "-metadata:s:a:1", "language=kor",
                 "-metadata:s:s:0", "language=eng", "-write_crc32", "0"]
    if path.stem == "fast":
        args += ["-movflags", "+faststart"]
    ffmpeg(*args, "-c", "copy", *tags, path)
    if matroska:
        return tail_tags(path)
    if ext in ("mp4", "mov"):
        return check_movie(path)
    return check_avi(path) if ext == "avi" else "MPEG-TS"


def test(exe, case):
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as tmp:
        if shutil.disk_usage(tmp).free < 10 * GIB:
            raise RuntimeError("Need 10 GiB of free space")
        path = Path(tmp) / (case + "." + ("mp4" if case == "fast" else case))
        print("RUN", case, flush=True)
        layout = make(path)
        size = path.stat().st_size
        assert size >= 5 * GIB // 2
        info = json.loads(run("ffprobe", "-v", "error", "-show_entries",
                              "stream=codec_name,codec_type:format_tags=title,comment", "-of", "json", path))
        print("STRUCT", case, size, layout, info, flush=True)
        if case in ("mkv", "webm"):
            assert [s["codec_type"] for s in info["streams"]] == ["video", "audio", "audio", "subtitle"]
        result = subprocess.run([exe, "largeFile", "-o", "-,txt"], timeout=30,
                                env=dict(os.environ, HC_TAG_LARGE_FILE=str(path)))
        return result.returncode == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("cases", nargs="*")
    args = parser.parse_args()
    if os.environ.get("HC_TAG_LARGE_TEST") != "1":
        parser.error("Set HC_TAG_LARGE_TEST=1 to create temporary multi-GiB files")
    pinned = json.loads(Path(__file__).with_name("expected.json").read_text(encoding="utf-8"))["encoderSha256"]
    with Path(shutil.which("ffmpeg")).open("rb") as f:
        digest = hashlib.sha256()
        for block in iter(lambda: f.read(1 << 20), b""):
            digest.update(block)
    if digest.hexdigest() != pinned:
        raise RuntimeError("Expected the pinned FFmpeg 8.1.2 build")
    failed = []
    for case in args.cases or CASES:
        if case not in CASES:
            parser.error(case)
        try:
            if test(args.exe.resolve(strict=True), case):
                continue
        except Exception:
            print(traceback.format_exc(), flush=True)
        failed.append(case)
    print("Failed cases", failed)
    return int(bool(failed))


if __name__ == "__main__":
    raise SystemExit(main())
