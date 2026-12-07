"""Capture real Windows application windows; no user images or production secrets."""
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import zipfile
from PIL import Image, ImageGrab

user=c.WinDLL("user32",use_last_error=True)
gdi=c.WinDLL("gdi32",use_last_error=True)
def bind(lib,name,restype,*argtypes):
    f=getattr(lib,name);f.restype=restype;f.argtypes=argtypes;return f

EnumProc=c.WINFUNCTYPE(w.BOOL,w.HWND,w.LPARAM)
enum=bind(user,"EnumWindows",w.BOOL,EnumProc,w.LPARAM)
visible=bind(user,"IsWindowVisible",w.BOOL,w.HWND)
pid_of=bind(user,"GetWindowThreadProcessId",w.DWORD,w.HWND,c.POINTER(w.DWORD))
get_title=bind(user,"GetWindowTextW",c.c_int,w.HWND,w.LPWSTR,c.c_int)
get_rect=bind(user,"GetWindowRect",w.BOOL,w.HWND,c.POINTER(w.RECT))
foreground=bind(user,"SetForegroundWindow",w.BOOL,w.HWND)
post=bind(user,"PostMessageW",w.BOOL,w.HWND,w.UINT,w.WPARAM,w.LPARAM)
dpi=bind(user,"GetDpiForWindow",w.UINT,w.HWND)
show=bind(user,"ShowWindow",w.BOOL,w.HWND,c.c_int)
iconic=bind(user,"IsIconic",w.BOOL,w.HWND)
zoomed=bind(user,"IsZoomed",w.BOOL,w.HWND)
client_rect=bind(user,"GetClientRect",w.BOOL,w.HWND,c.POINTER(w.RECT))
client_screen=bind(user,"ClientToScreen",w.BOOL,w.HWND,c.POINTER(w.POINT))
get_foreground=bind(user,"GetForegroundWindow",w.HWND)
send=bind(user,"SendMessageW",c.c_ssize_t,w.HWND,w.UINT,w.WPARAM,w.LPARAM)

def find_window(proc,title,timeout=25):
    until=time.monotonic()+timeout
    while time.monotonic()<until:
        assert proc.poll() is None,f"GUI exited: {proc.returncode}"
        found=[]
        @EnumProc
        def visit(hwnd,_):
            pid=w.DWORD()
            pid_of(hwnd,c.byref(pid))
            if pid.value==proc.pid and visible(hwnd):
                buf=c.create_unicode_buffer(256);get_title(hwnd,buf,len(buf))
                if title in buf.value: found.append(hwnd)
            return True
        enum(visit,0)
        if found: return found[0]
        time.sleep(.15)
    raise AssertionError(f"Window not found: {title}")

def capture(hwnd,output,expected):
    # Pillow's Windows HWND capture uses PrintWindow. Screen capture is a fallback
    # only when a real foreground window is available; never synthesize an image.
    foreground(hwnd)
    time.sleep(.3)
    try:
        im=ImageGrab.grab(window=hwnd).convert("RGB")
    except Exception:
        im=None
    def check(im):
        if im is None:return False
        counts=dict((rgb,n) for n,rgb in im.getcolors(im.width*im.height))
        return all(counts.get(tuple(bytes.fromhex(h)),0)>=n for h,n in expected)
    if not check(im):
        r=w.RECT();assert get_rect(hwnd,c.byref(r))
        try: fallback=ImageGrab.grab(bbox=(r.left,r.top,r.right,r.bottom),all_screens=True).convert("RGB")
        except Exception: fallback=None
        if check(fallback):im=fallback
    if im is not None:im.save(output)
    assert check(im),f"Visual colors missing from {output.name}; inspect screenshot"
    print(f"Captured {output.name}: {im.size}, dpi={dpi(hwnd)}",flush=True)
    return im

def check_chrome(hwnd,im,theme):
    outer=w.RECT();client=w.RECT();origin=w.POINT(0,0)
    assert get_rect(hwnd,c.byref(outer)) and client_rect(hwnd,c.byref(client)) and client_screen(hwnd,c.byref(origin))
    assert (origin.x,origin.y,client.right,client.bottom)==(outer.left,outer.top,outer.right-outer.left,outer.bottom-outer.top),"unexpected non-client frame"
    scale=dpi(hwnd)/96
    colors=dict((rgb,n) for n,rgb in im.crop((0,0,im.width,round(32*scale))).getcolors(im.width*im.height))
    assert all(colors.get(tuple(bytes.fromhex(h)),0)<10 for h in ("ff605c","ffbd44","00ca4e")), "macOS caption buttons still present"
    fill=tuple(bytes.fromhex("ffffff" if theme=="Light" else "1f1f20"))
    for x in (round(4*scale),im.width-1-round(4*scale)):
        assert im.getpixel((x,im.height//2))==fill,("extra frame",theme,x)

def activation_cycle(proc,hwnd,app,out,theme,palette,baseline):
    other=subprocess.Popen([str(app),"--ui-preview-test","empty"],cwd=app.parent);other_hwnd=None
    switched=False
    try:
        other_hwnd=find_window(other,"ImageOptimWin")
        for i in range(3):
            foreground(other_hwnd);time.sleep(.15)
            switched |= get_foreground()==other_hwnd
            send(hwnd,0x0086,0,0)
            foreground(hwnd);send(hwnd,0x0086,1,0);time.sleep(.15)
        show(hwnd,6);time.sleep(.2);assert iconic(hwnd),"minimize failed"
        show(hwnd,9);time.sleep(.2);assert not iconic(hwnd),"restore failed"
        show(hwnd,3);time.sleep(.2);assert zoomed(hwnd),"maximize failed"
        show(hwnd,9);time.sleep(.2);assert not zoomed(hwnd),"unmaximize failed"
    finally:stop(other,other_hwnd)
    after=capture(hwnd,out/f"native-{theme.lower()}-reactivated.png",palette)
    assert after.size==baseline.size,(after.size,baseline.size)
    check_chrome(hwnd,after,theme)
    print(f"Activation/minimize/maximize/restore frame PASS ({theme}); foreground switch observed={switched}",flush=True)

def stop(proc,hwnd=None):
    if hwnd:post(hwnd,0x0010,0,0)
    try:proc.wait(timeout=8)
    except subprocess.TimeoutExpired:
        proc.terminate()
        try:proc.wait(timeout=5)
        except subprocess.TimeoutExpired:proc.kill();proc.wait()

def main():
    app=Path(sys.argv[1]).resolve();archive=Path(sys.argv[2]).resolve();out=Path(sys.argv[3]).resolve()
    out.mkdir(parents=True,exist_ok=True)
    settings=Path(os.environ["LOCALAPPDATA"])/"ImageOptimWin"/"settings.json"
    settings.parent.mkdir(parents=True,exist_ok=True)
    previous=settings.read_bytes() if settings.exists() else None
    try:
        # Old package has been RSA/hash-verified by release_tools transition.
        with tempfile.TemporaryDirectory(prefix="imageoptim-ui-reference-") as tmp:
            old=Path(tmp)/"old";old.mkdir()
            with zipfile.ZipFile(archive) as z:z.extractall(old)
            # Only the disposable reference copy: suppress its startup network check.
            (old/"update-config.json").unlink(missing_ok=True)
            for theme,palette in (
                ("Light",[("f2f2f3",100),("f7f7f8",100),("f5f5f6",100),("ffffff",100),("ff605c",10),("ffbd44",10),("00ca4e",10)]),
                ("Dark",[("39393a",100),("242425",100),("2a2a2b",100),("1f1f20",100),("ff605c",10),("ffbd44",10),("00ca4e",10)])):
                settings.write_text(json.dumps({"ThemeMode":theme}),encoding="utf-8")
                proc=subprocess.Popen([str(old/"ImageOptim.Win.exe")],cwd=old);hwnd=None
                try:
                    hwnd=find_window(proc,"ImageOptim");capture(hwnd,out/f"wpf-{theme.lower()}-empty.png",palette)
                finally:stop(proc,hwnd)
                proc=subprocess.Popen([str(app),"--ui-preview-test","empty"],cwd=app.parent);hwnd=None
                try:
                    native_palette=[(h,n) for h,n in palette if h not in ("ff605c","ffbd44","00ca4e")]
                    hwnd=find_window(proc,"ImageOptimWin");im=capture(hwnd,out/f"native-{theme.lower()}-empty.png",native_palette)
                    scale=dpi(hwnd)/96
                    assert abs(im.width/scale-680)<=8 and abs(im.height/scale-450)<=8,im.size
                    check_chrome(hwnd,im,theme)
                    activation_cycle(proc,hwnd,app,out,theme,native_palette,im)
                finally:stop(proc,hwnd)
            settings.write_text(json.dumps({"ThemeMode":"Light"}),encoding="utf-8")
            for mode,title,colors in (
                ("rows","ImageOptimWin",[("f6f6f7",100),("dceafe",100),("f2f2f3",100)]),
                ("preferences","偏好设置",[("f7f7f8",100),("ffffff",100),("d7d8dc",20)]),
                ("update","软件更新",[("ffffff",100),("f8f8f9",50),("d7d8dc",20)])):
                proc=subprocess.Popen([str(app),"--ui-preview-test",mode],cwd=app.parent);hwnd=None
                try:
                    hwnd=find_window(proc,title);capture(hwnd,out/f"native-{mode}.png",colors)
                    if mode=="preferences":
                        for i,name in ((1,"quality"),(2,"level"),(3,"about")):
                            post(hwnd,0x0111,220+i,0);time.sleep(.2)
                            capture(hwnd,out/f"native-preferences-{name}.png",colors)
                finally:stop(proc,hwnd)
    finally:
        if previous is None:settings.unlink(missing_ok=True)
        else:settings.write_bytes(previous)
    print("Native visual color/layout checks passed; screenshots require visual parity review.",flush=True)

if __name__=="__main__":main()
