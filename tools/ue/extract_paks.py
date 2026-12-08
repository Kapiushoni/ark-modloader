"""Take the game's paks out of its .obb files (zip archives, stored) for tools/ue/arkexport.

  python -I tools/ue/extract_paks.py work/obb work/paks     # ~2.4 GB
"""
import os
import shutil
import sys
import zipfile


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, dst = sys.argv[1:]
    os.makedirs(dst, exist_ok=True)
    for name in sorted(os.listdir(src)):
        if not name.endswith(".obb"):
            continue
        with zipfile.ZipFile(os.path.join(src, name)) as z:
            for info in z.infolist():
                if info.filename.endswith(".pak"):
                    out = os.path.join(dst, os.path.basename(info.filename))
                    with z.open(info) as s, open(out, "wb") as d:
                        shutil.copyfileobj(s, d, 1 << 24)
                    print(f"{name}: {info.filename} -> {out} ({info.file_size >> 20} MB)")


if __name__ == "__main__":
    main()
