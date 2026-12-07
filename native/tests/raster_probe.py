"""Exercise the compiled Win32 application on generated raster and SVG fixtures.
No user image is ever used. Test replacement, restore, cancellation, and invalid input."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from PIL import Image, ImageDraw, ImageSequence

app = Path(sys.argv[1]).resolve(strict=True)
def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def invoke(mode, *paths, expected=0, env=None):
    proc = subprocess.run([str(app), mode, *(str(p) for p in paths)], timeout=120, env=env)
    assert proc.returncode == expected, (mode, paths, proc.returncode, expected)
def pixels(path):
    with Image.open(path) as im:
        loop = im.info.get("loop")
        frames = [(frame.size, frame.convert("RGBA").tobytes(), frame.info.get("duration"))
                  for frame in ImageSequence.Iterator(im)]
        return (loop, frames)

with tempfile.TemporaryDirectory(prefix="native-image-test-") as d:
    root=Path(d)
    backup_dir=root/'session-backups'; backup_dir.mkdir()
    temp_dir=root/'session-temp'; temp_dir.mkdir()
    session_env={**os.environ,'TEMP':str(temp_dir),'TMP':str(temp_dir)}
    legacy=root/'.imageoptim-backup-legacy.png'; legacy.write_bytes(b'legacy recovery fixture')
    # Unicode/space paths and compressible, non-optimized source images.
    png=root/"测试 原图.png"
    im=Image.new("RGBA",(128,128),(0,0,0,0))
    ImageDraw.Draw(im).rectangle((12,12,96,96),fill=(30,160,80,180))
    im.save(png,compress_level=0)
    jpg=root/"测试 原图.jpg"
    rgb=Image.new("RGB",(128,128),(40,90,150))
    ImageDraw.Draw(rgb).rectangle((16,16,80,80),fill=(200,100,25))
    rgb.save(jpg,quality=95,optimize=False)
    gif=root/"测试 动画.gif"
    a=Image.new("RGB",(128,128),"white")
    b=a.copy()
    ImageDraw.Draw(a).rectangle((15,20,50,55),fill="red")
    ImageDraw.Draw(b).rectangle((60,20,95,55),fill="blue")
    a.save(gif,save_all=True,append_images=[b],duration=[100,200],loop=0,optimize=False)
    svg=root/"测试 图形.svg"
    svg.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="128" height="128">' +
        '<!-- metadata -->'*30 + '<rect width="100" height="100" fill="#ff0000"/></svg>',encoding="utf-8")
    for path in (png,jpg,gif,svg):
        before=sha(path)
        invoke("--self-test",path)
        invoke("--cancel-test",path)
        assert sha(path)==before, "candidate or cancellation changed original"
        print("candidate + cancellation PASS:",path.suffix,flush=True)
    for path in (png,jpg,gif,svg):
        before=sha(path); old_size=path.stat().st_size
        old_pixels=None if path.suffix==".svg" else pixels(path)
        invoke("--commit-only-test",path,backup_dir)
        assert set(root.glob(".imageoptim-backup-*"))=={legacy}, "new source-directory backup leaked"
        backups=list(backup_dir.glob("*"+path.suffix))
        assert len(backups)==1, backups
        backup=backups[0]
        assert sha(backup)==before
        new_size=path.stat().st_size
        assert new_size<old_size
        if old_pixels is not None:
            assert pixels(path)==old_pixels, "raster pixels or animation changed"
        invoke("--restore-test",path,backup)
        assert sha(path)==before and not backup.exists()
        print(f"replace + exact restore PASS {path.suffix}: {old_size} -> {new_size} bytes",flush=True)
    before=sha(png)
    invoke("--session-backup-test",png,env=session_env)
    assert sha(png)!=before
    assert not list((temp_dir/"ImageOptimWin").glob("*")), "session backups not cleaned"
    assert set(root.glob(".imageoptim-backup-*"))=={legacy} and legacy.read_bytes()==b"legacy recovery fixture"
    print("Session backup cleanup and legacy recovery preservation PASS",flush=True)
    invoke("--lossy-test",png)
    bad=root/"invalid.png"
    bad.write_bytes(b"not a png")
    before=sha(bad)
    invoke("--self-test",bad,expected=2)
    assert sha(bad)==before
    print("All raster/SVG integration tests passed",flush=True)
