"""Bundle just the manifest and bytecode of one trusted APK into a PS5 build."""
import hashlib
import pathlib
import re
import sys
import zipfile


def read_entry(archive, name, limit):
    info = archive.getinfo(name)
    if not 0 < info.file_size <= limit:
        raise ValueError(f"Invalid {name} size (limit {limit} bytes)")
    if info.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
        raise ValueError(f"Unsupported compression for {name}")
    return archive.read(info)


def emit(out, name, data):
    out.write(f"static const uint8_t {name}[] = {{\n")
    for i in range(0, len(data), 32):
        out.write(",".join(str(b) for b in data[i:i + 32]) + ",\n")
    out.write("};\n")


def main(source, output, expected):
    digest = hashlib.sha256()
    with open(source, "rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    if digest.hexdigest() != expected:
        raise ValueError("APK changed after configuration. Reconfigure the build.")
    with zipfile.ZipFile(source) as apk:
        names = apk.namelist()
        dex_files = [n for n in names if re.fullmatch(r"classes[0-9]*\.dex", n)]
        if dex_files != ["classes.dex"] or names.count("AndroidManifest.xml") != 1:
            raise ValueError("Expected one AndroidManifest.xml and only classes.dex")
        xml = read_entry(apk, "AndroidManifest.xml", 256 * 1024)
        dex = read_entry(apk, "classes.dex", 8 * 1024 * 1024)
    if not dex.startswith(b"dex\n035\0") or not xml.startswith(b"\x03\x00"):
        raise ValueError("Expected DEX 035 and a binary Android manifest")
    path = pathlib.Path(output)
    temp = path.with_suffix(".tmp")
    with temp.open("w", encoding="ascii") as out:
        out.write('#include "android/activity_host.h"\n')
        out.write("namespace ps5droid::android {\n")
        emit(out, "kManifest", xml)
        emit(out, "kBytecode", dex)
        out.write("""
ActivityResult run_bundled_activity(const ActivityInput& input) {
    return run_activity_data({kManifest, kManifest + sizeof(kManifest)},
                             {kBytecode, kBytecode + sizeof(kBytecode)}, input);
}
} // namespace ps5droid::android
""")
    temp.replace(path)


if __name__ == "__main__":
    main(*sys.argv[1:])
