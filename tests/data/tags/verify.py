"""Independent FFprobe and structural oracle, without linking HyperTag parsers."""
import hashlib
import json
from pathlib import Path
from struct import unpack_from
import subprocess
import sys
import tempfile
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parent


def check(condition, context):
    if not condition:
        raise ValueError(context)


def syncsafe(raw):
    total = 0
    for byte in raw:
        check(byte < 128, "invalid syncsafe byte")
        total = (total << 7) + byte
    return total


def id3(data):
    check(data.startswith(b"ID3\x04"), "ID3 version")
    end = 10 + syncsafe(data[6:10])
    pos, result = 10, {}
    while pos < end:
        frame = data[pos:pos + 4]
        length = syncsafe(data[pos + 4:pos + 8])
        pos += 10
        check(length > 1 and pos + length <= end and data[pos] == 3, frame)
        parts = data[pos + 1:pos + length].decode("utf8").split("\0")
        if frame == b"TIT2":
            result["tag.title"] = parts[0]
        if frame == b"TPE1":
            result["tag.artist"] = parts
        if frame == b"TXXX":
            check(parts[0] == "MOOD._한", "user key")
            result["tag.raw.id3v2.TXXX_3AMOOD_2E_5F_ED_95_9C"] = parts[1]
        pos += length
    return result


def exif(data):
    tiff = data[data.index(b"Exif\0\0") + 6:]
    check(tiff[:4] == b"II*\0", "little endian TIFF")

    def directory(offset):
        count, = unpack_from("<H", tiff, offset)
        return {key: (count, value) for key, _, count, value in
                (unpack_from("<HHII", tiff, offset + 2 + 12*i) for i in range(count))}

    def text(pair):
        size, offset = pair
        return tiff[offset:offset + size - 1].decode("ascii")

    first = directory(unpack_from("<I", tiff, 4)[0])
    taken = text(directory(first[34665][1])[36867])
    return {"tag.photo.camera": text(first[272]), "tag.photo.taken": taken[:10].replace(":", "-") + "T" + taken[11:]}


def inspect(path, data):
    ext = path.suffix
    if ext == ".dng":
        count, = unpack_from("<H", data, 8)
        tags = {key: (n, val) for key, _, n, val in
                (unpack_from("<HHII", data, 10 + 12*i) for i in range(count))}
        check(50706 in tags and tags[273][1] + tags[279][1] == len(data), path)
        length, offset = tags[272]
        return {"tag.photo.camera": data[offset:offset + length - 1].decode("ascii"),
                "tag.photo.width": tags[256][1], "tag.photo.height": tags[257][1]}
    if ext == ".xmp":
        root = ElementTree.fromstring(data)
        value = next(e.attrib["{http://ns.adobe.com/xap/1.0/}Rating"] for e in root.iter() if e.attrib)
        return {"tag.rating": int(value)}
    info = json.loads(subprocess.check_output(["ffprobe", "-v", "error", "-of", "json", "-show_entries",
                                               "stream=width,height,codec_name:stream_tags:format_tags", path]))
    stream = info["streams"][0]
    check(stream["codec_name"], path)
    tags = stream.get("tags", {}) | info["format"].get("tags", {})
    result = {}
    if "width" in stream:
        prefix = "tag.photo." if ext in {".jpg", ".png", ".tiff", ".webp", ".heic", ".avif"} else "tag.video."
        result.update({prefix + dimension: stream[dimension] for dimension in ("width", "height")})
    if ext == ".jpg":
        result.update(exif(data))
    elif ext == ".png":
        i = data.index(b"tEXt")
        size, = unpack_from(">I", data, i - 4)
        name, title = data[i + 4:i + 4 + size].split(b"\0")
        check(name == b"Title", path)
        result["tag.title"] = title.decode("latin1")
    elif ext == ".mp3":
        result.update(id3(data))
    elif ext == ".dff":
        start = data.index(b"ID3 ") + 12
        result["tag.title"] = id3(data[start:])["tag.title"]
    elif ext != ".avif":
        result.update({"tag.title": val for key, val in tags.items() if key.lower() == "title"})
    return result


def malformed(path, data):
    if path.suffix == ".png":
        width, height = unpack_from(">II", data, 16)
        check(width * height > 40000000, path)
        check(b"IDAT" not in data, path)
        return "tag-invalid"
    if path.suffix == ".mp3":
        check(10 + syncsafe(data[6:10]) > len(data), path)
    elif path.suffix == ".mp4":
        check(int.from_bytes(data[:4], "big") > len(data), path)
    elif path.suffix == ".tiff":
        first, = unpack_from("<I", data, 4)
        count, = unpack_from("<H", data, first)
        check(first == unpack_from("<I", data, first + 2 + 12*count)[0], path)
    else:
        raise ValueError(path)
    return "tag-invalid"


def main():
    expected = json.loads((ROOT / "expected.json").read_text(encoding="utf8"))
    with tempfile.TemporaryDirectory() as work:
        subprocess.run([sys.executable, ROOT / "generate.py", "--output", work], check=True)
        actual = json.loads((Path(work) / "expected.json").read_text(encoding="utf8"))
        check(expected == actual, "regeneration mismatch; verify FFmpeg version/hash in expected.json")
        paths = {f["path"] for f in expected["files"]}
        check(paths == {p.relative_to(ROOT).as_posix() for p in ROOT.glob("*/*") if p.is_file()}, "fixture list")
        for entry in expected["files"]:
            path = ROOT / entry["path"]
            data = path.read_bytes()
            check(data == (Path(work) / entry["path"]).read_bytes(), path)
            check(hashlib.sha256(data).hexdigest() == entry["sha256"], path)
            if entry["error"]:
                check(malformed(path, data) == entry["error"], path)
            else:
                fields = inspect(path, data)
                check(fields == entry["fields"], (path, fields, entry["fields"]))
    print(len(paths), "synthetic fixtures verified")


if __name__ == "__main__":
    main()
