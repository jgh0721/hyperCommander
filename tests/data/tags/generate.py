"""Regenerate with Python 3.10+ and FFmpeg 8.1.2. No input media or network.
All samples consist of synthetic silence, flat color, or literal fixture data.
The APE sample exercises container metadata only, not audio decode.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
from struct import pack, unpack_from
import subprocess
import zlib
import tempfile

TITLE = "HC synthetic"
CORE = {"mp3", "flac", "m4a", "jpg", "png", "mp4", "mkv"}
AUDIO = {"mp3": "libmp3lame", "flac": "flac", "m4a": "aac", "ogg": "libvorbis",
         "opus": "libopus", "wv": "wavpack", "wav": "pcm_s16le", "aiff": "pcm_s16be", "wma": "wmav2"}
VIDEO = {"mp4": "mpeg4", "mkv": "ffv1", "mov": "mpeg4", "m4v": "mpeg4",
         "webm": "libvpx", "avi": "mpeg4", "ts": "mpeg2video", "wmv": "wmv2"}
IMAGES = {"jpg": "mjpeg", "png": "png", "webp": "libwebp", "tiff": "tiff", "avif": "libaom-av1"}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def encode(path, ext, codec):
    args = ["ffmpeg", "-v", "error", "-nostdin", "-y", "-f", "lavfi"]
    if ext in AUDIO:
        args += ["-i", "anullsrc=r=44100:cl=mono", "-t", "0.1", "-c:a", codec]
    else:
        args += ["-i", "color=c=blue:s=32x32:r=25", "-frames:v", "1" if ext in IMAGES else ("25" if ext == "ts" else "5"), "-c:v", codec]
    args += ["-threads", "1", "-bitexact", "-map_metadata", "-1"]
    if ext not in IMAGES:
        args += ["-metadata", "title=" + TITLE]
    if ext == "m4v":
        args += ["-f", "mp4"]
    if ext == "mp3":
        args += ["-id3v2_version", "4", "-write_xing", "0"]
    subprocess.run(args + [path], check=True)
    return path.read_bytes()


def size7(n):
    return bytes((n >> shift) & 127 for shift in (21, 14, 7, 0))


def id3():
    data = b""
    for key, value in [(b"TIT2", TITLE), (b"TPE1", "First\0Second"), (b"TXXX", "MOOD._한\0calm")]:
        body = b"\x03" + value.encode()
        data += key + size7(len(body)) + b"\0\0" + body
    return b"ID3\x04\0\0" + size7(len(data)) + data


def png_chunk(name, data):
    return pack(">I", len(data)) + name + data + pack(">I", zlib.crc32(name + data))


def jpeg(data):
    # TIFF IFD0, DateTimeOriginal in the nested EXIF IFD; no GPS or device ID.
    def entry(tag, kind, count, offset):
        return pack("<HHII", tag, kind, count, offset)
    tiff = b"II*\0\x08\0\0\0" + pack("<H", 2) + entry(272, 2, 6, 38) + entry(34665, 4, 1, 44)
    tiff += bytes(4) + b"HC-01\0" + pack("<H", 1) + entry(36867, 2, 20, 62)
    tiff += bytes(4) + b"2024:01:02 03:04:05\0"
    return data[:2] + b"\xff\xe1" + pack(">H", len(tiff) + 8) + b"Exif\0\0" + tiff + data[2:]


def dsf():
    body = b"\x69" * 4096
    chunks = b"fmt " + pack("<QIIIIIIQII", 52, 1, 0, 1, 1, 2822400, 1, 32768, 4096, 0)
    chunks += b"data" + pack("<Q", 12 + len(body)) + body
    end = 28 + len(chunks)
    return b"DSD " + pack("<QQQ", 28, end + len(id3()), end) + chunks + id3(), body


def dff():
    def chunk(tag, data):
        return tag + pack(">Q", len(data)) + data + bytes(len(data) % 2)
    body = b"\x69" * 4096
    props = b"SND " + chunk(b"FS  ", pack(">I", 2822400)) + chunk(b"CHNL", b"\0\x01C   ")
    props += chunk(b"CMPR", b"DSD \x0e" + b"not compressed")
    return chunk(b"FRM8", b"DSD " + chunk(b"FVER", b"\x01\x05\0\0") + chunk(b"PROP", props)
                 + chunk(b"DSD ", body) + chunk(b"ID3 ", id3())), body


def ape():
    body = b"MAC " + pack("<HHIIIIIII", 3990, 0, 52, 24, 4, 0, 8, 0, 0) + bytes(16)
    body += pack("<HHIIIHHII", 2000, 0, 73728, 1, 1, 16, 1, 44100, 80) + bytes(8)
    item = pack("<II", len(TITLE), 0) + b"Title\0" + TITLE.encode()
    footer = b"APETAGEX" + pack("<IIII", 2000, len(item) + 32, 1, 0) + bytes(8)
    return body + item + footer, body


def dng():
    # Minimal uncompressed Bayer DNG, identity color matrix, constant sensor samples.
    side = 64
    pixels = pack("<H", 128) * (side * side)
    model = b"HC synthetic\0"
    matrix = b"".join(pack("<ii", int(i % 4 == 0), 1) for i in range(9))
    tags = {254: (4, 1, 0), 256: (4, 1, side), 257: (4, 1, side), 258: (3, 1, 16),
            259: (3, 1, 1), 262: (3, 1, 32803), 271: (2, 3, b"HC\0\0"), 272: (2, len(model), model),
            273: (4, 1, 0), 277: (3, 1, 1), 278: (4, 1, side), 279: (4, 1, len(pixels)),
            284: (3, 1, 1), 33421: (3, 2, pack("<HH", 2, 2)), 33422: (1, 4, b"\0\1\1\2"),
            50706: (1, 4, b"\1\4\0\0"), 50707: (1, 4, b"\1\1\0\0"), 50708: (2, len(model), model),
            50717: (4, 1, 65535), 50721: (10, 9, matrix), 50778: (3, 1, 21)}
    offset = 8 + 2 + 12 * len(tags) + 4
    extra = b""
    for key, (kind, count, value) in tags.items():
        if isinstance(value, bytes) and len(value) > 4:
            tags[key] = kind, count, offset + len(extra)
            extra += value + bytes(len(value) % 2)
    tags[273] = 4, 1, offset + len(extra)
    header = b"II*\0\x08\0\0\0" + pack("<H", len(tags))
    for key, (kind, count, value) in tags.items():
        header += pack("<HHI", key, kind, count) + (value if isinstance(value, bytes) else pack("<I", value))
    return header + bytes(4) + extra + pixels, pixels


def box(tag, data):
    return pack(">I", len(data) + 8) + tag + data


def heic():
    # Use one synthetic HEVC keyframe and its decoder configuration.
    with tempfile.TemporaryDirectory() as work:
        path = Path(work) / "blue.mp4"
        subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "color=blue:s=32x32",
                        "-frames:v", "1", "-c:v", "libx265", "-threads", "1", "-bitexact",
                        "-x265-params", "log-level=error:pools=none:frame-threads=1:info=0", path], check=True)
        movie = path.read_bytes()
    i = movie.index(b"hvcC") - 4
    config = movie[i:i + unpack_from(">I", movie, i)[0]]
    body = payload(movie, "mp4")
    ftyp = box(b"ftyp", b"heic\0\0\0\0mif1heic")
    hdlr = box(b"hdlr", bytes(8) + b"pict" + bytes(13))
    pitm = box(b"pitm", bytes(4) + b"\0\x01")
    infe = box(b"infe", b"\x02\0\0\0\0\x01\0\0hvc1\0")
    iinf = box(b"iinf", bytes(4) + b"\0\x01" + infe)
    ipco = box(b"ipco", box(b"ispe", pack(">III", 0, 32, 32)) + config)
    ipma = box(b"ipma", pack(">IIHBBB", 0, 1, 1, 2, 1, 130))
    iloc = box(b"iloc", bytes(4) + b"\x44\0\0\x01\0\x01\0\0\0\x01" + bytes(8))
    prefix = ftyp + box(b"meta", bytes(4) + hdlr + pitm + iloc + iinf + box(b"iprp", ipco + ipma))
    prefix = prefix.replace(iloc, iloc[:-8] + pack(">II", len(prefix) + 8, len(body)))
    return prefix + box(b"mdat", body), body


def payload(data, ext):
    if ext == "mp3":
        return data[len(id3()):]
    if ext == "flac":
        offset = 4
        while True:
            last = data[offset] & 128
            offset += 4 + int.from_bytes(data[offset + 1:offset + 4], "big")
            if last:
                return data[offset:]
    if ext in {"mp4", "m4a", "mov", "m4v", "avif"}:
        offset = data.index(b"mdat")
        return data[offset + 4:offset - 4 + unpack_from(">I", data, offset - 4)[0]]
    if ext in {"mkv", "webm"}:
        return data[data.index(b"\x1f\x43\xb6\x75"):data.rfind(b"\x1c\x53\xbb\x6b")]
    if ext == "jpg":
        return data[data.index(b"\xff\xda"):]
    if ext == "png":
        start = data.index(b"IDAT")
        return data[start + 4:start + 4 + unpack_from(">I", data, start - 4)[0]]
    return data


def generate(root):
    for folder in ("core", "extra", "broken"):
        (root / folder).mkdir(exist_ok=True, parents=True)
    rows = []

    def save(name, data, body, fields, payload_kind, error=None):
        (root / name).write_bytes(data)
        rows.append(dict(path=name, sha256=sha(data), bytes=len(data), payloadSha256=sha(body),
                         payload=payload_kind, fields=fields, error=error))

    for ext, codec in (AUDIO | VIDEO | IMAGES).items():
        name = ("core/" if ext in CORE else "extra/") + "sample." + ext
        data = encode(root / name, ext, codec)
        fields = {"tag.title": TITLE} if ext not in IMAGES and ext != "ts" else {}
        if ext in VIDEO or ext in IMAGES:
            key = "tag.photo." if ext in IMAGES else "tag.video."
            fields.update({key + "width": 32, key + "height": 32})
        if ext == "mp3":
            data = id3() + data[10 + sum(n << (7 * (3-i)) for i, n in enumerate(data[6:10])):]
            fields.update({"tag.artist": ["First", "Second"], "tag.raw.id3v2.TXXX_3AMOOD_2E_5F_ED_95_9C": "calm"})
        elif ext == "jpg":
            data = jpeg(data)
            fields.update({"tag.photo.camera": "HC-01", "tag.photo.taken": "2024-01-02T03:04:05"})
        elif ext == "png":
            data = data[:33] + png_chunk(b"tEXt", b"Title\0" + TITLE.encode()) + data[33:]
            fields["tag.title"] = TITLE
        body = payload(data, ext)
        save(name, data, body, fields, "whole" if body == data else "media")
    for ext, build in {"dsf": dsf, "dff": dff, "ape": ape, "heic": heic}.items():
        data, body = build()
        fields = {"tag.title": TITLE} if ext != "heic" else {"tag.photo.width": 32, "tag.photo.height": 32}
        save("extra/sample." + ext, data, body, fields, "metadata-only" if ext == "ape" else "media")
    data, body = dng()
    save("extra/sample.dng", data, body, {"tag.photo.camera": "HC synthetic",
         "tag.photo.width": 64, "tag.photo.height": 64}, "media")
    xmp = (b'<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">'
           b'<rdf:Description rdf:about="" xmlns:xmp="http://ns.adobe.com/xap/1.0/" xmp:Rating="0"/>'
           b'</rdf:RDF></x:xmpmeta>\r\n')
    save("extra/sample.xmp", xmp, xmp, {"tag.rating": 0}, "whole")
    bad = {"cut.mp3": id3()[:17], "length.mp4": b"\xff\xff\xff\xffmoov" + bytes(12),
           "pixels.png": b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", pack(">IIBBBBB", 100000, 100000, 8, 2, 0, 0, 0))
                         + png_chunk(b"IEND", b""),
           "cycle.tiff": b"II*\0\x08\0\0\0\0\0\x08\0\0\0"}
    for name, data in bad.items():
        save("broken/" + name, data, data, {}, "whole", "tag-invalid")
    manifest = dict(source="Synthetic silence, solid blue and hand-built metadata only. No camera RAW or GPS.",
                    generator="Python 3.10+ generate.py --output <empty-directory>",
                    encoder=subprocess.check_output(["ffmpeg", "-version"]).decode().splitlines()[0],
                    encoderSha256=sha(Path(shutil.which("ffmpeg")).read_bytes()), files=rows)
    (root / "expected.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
                                        encoding="utf8", newline="\r\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    generate(parser.parse_args().output)
