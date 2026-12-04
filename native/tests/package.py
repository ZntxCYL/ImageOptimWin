"""Package only the native production components, excluding test keys/executables."""
import json
from pathlib import Path
import sys
import zipfile
root=Path(sys.argv[1])
out=Path(sys.argv[2])
version=sys.argv[3]
(root/"native-build.json").write_text(json.dumps({"repository":"ZntxCYL/ImageOptimWin","architecture":"native-win-x64","version":version}),encoding="utf-8")
names=["ImageOptim.Win.exe","ImageOptim.Updater.exe","native-build.json","tools/oxipng.exe","tools/pngquant.exe","tools/jpegoptim.exe","tools/jpegtran.exe","tools/gifsicle.exe","tools/svgm.exe"]
assert all((root/n).is_file() for n in names)
assert not (root/"tools/node.exe").exists() and not (root/"tools/svgo").exists()
assert not any(p.name.lower().endswith((".dll",".pem",".key")) and (p.suffix.lower()!=".dll" or p.name.lower() in ("coreclr.dll","hostfxr.dll","hostpolicy.dll")) for p in root.rglob("*") if p.is_file())
with zipfile.ZipFile(out,"w",zipfile.ZIP_DEFLATED,compresslevel=9) as z:
    for p in sorted(root.rglob("*")):
        if p.is_file(): z.write(p,p.relative_to(root).as_posix())
with zipfile.ZipFile(out) as z:
    assert z.testzip() is None
    for p in z.infolist():
        if p.filename.lower().endswith(".exe"): print(f"{p.filename}: {p.file_size} bytes / {p.compress_size} compressed")
print("NATIVE ZIP bytes:",out.stat().st_size,flush=True)
assert out.stat().st_size < 10*1024*1024, "Native bundle exceeds 10 MiB target"
