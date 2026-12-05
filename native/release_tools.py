#!/usr/bin/env python3
"""Prepare/verify native releases and genuine legacy-updater transition bundles.
Native assets never contain .NET/Node.js. The optional legacy asset uses the
old, signed v0.9.6 runtime files solely to satisfy the old updater's layout gate.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time
import uuid
import zipfile
import os
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding

ROOT=Path(__file__).resolve().parent.parent
CONFIG=ROOT/"src/ImageOptim.Win/update-config.json"
VERSION=(ROOT/"native/VERSION").read_text().strip()
REPO="ZntxCYL/ImageOptimWin"
NATIVE="ImageOptimWin-native-win-x64.zip"
LEGACY="ImageOptimWin-win-x64-Bundled.zip"
OLD_TAG="v0.9.6"
OLD_SHA="79027b54064106e3dbdd836436f40e6698527a620f2dc05263360d2a3c6b2c08"
OLD_SIZE=132847844
SPECS=((NATIVE,"native-update-manifest.json","native-update-manifest.sig"),
       (LEGACY,"update-manifest.json","update-manifest.sig"))
EXECUTABLES={"ImageOptim.Win.exe","ImageOptim.Updater.exe",
             *("tools/"+name+".exe" for name in ("oxipng","pngquant","jpegoptim","jpegtran","cjpeg","djpeg","gifsicle","svgm"))}
REQUIRED=EXECUTABLES|{"native-build.json","update-config.json"}
NATIVE_LIMIT=10*1024*1024
LEGACY_LIMIT=40*1024*1024
def require(v,msg):
    if not v: raise RuntimeError(msg)
def public_key(config=CONFIG):
    cfg=json.loads(config.read_text(encoding="utf-8"))
    require(cfg["repository"]==REPO,"Wrong repository")
    return serialization.load_pem_public_key(cfg["publicKeyPem"].encode())
def sha(path):
    with path.open("rb") as f: return hashlib.file_digest(f,"sha256").hexdigest()
def verify_signature(m,s,key):
    key.verify(s.read_bytes(),m.read_bytes(),padding.PKCS1v15(),hashes.SHA256())
    return json.loads(m.read_bytes())
def verify_old(directory):
    z=directory/LEGACY
    m=verify_signature(directory/"update-manifest.json",directory/"update-manifest.sig",public_key())
    require(m==dict(repository=REPO,tag=OLD_TAG,version=OLD_TAG[1:],archive=LEGACY,sha256=OLD_SHA,size=OLD_SIZE),"Unexpected old signed manifest")
    require(z.stat().st_size==OLD_SIZE and sha(z)==OLD_SHA,"Old archive mismatch")
    with zipfile.ZipFile(z) as f:
        require(f.testzip() is None,"Old ZIP CRC failure")
        require({"ImageOptim.Win.exe","ImageOptim.Updater.exe","tools/node.exe","tools/svgo/node_modules/svgo/bin/svgo"}<=set(f.namelist()),"Old bundle incomplete")
    return z
def validate(path,legacy=False):
    limit=LEGACY_LIMIT if legacy else NATIVE_LIMIT
    require(path.stat().st_size<limit,"Transition size target exceeded" if legacy else "Native size target exceeded")
    with zipfile.ZipFile(path) as z:
        names=set(z.namelist())
        folded={n.casefold() for n in names}
        require(len(folded)==len(z.infolist()) and z.testzip() is None,"Invalid ZIP")
        require(REQUIRED<=names,"Missing native components")
        allowed_exes=EXECUTABLES|({"tools/node.exe"} if legacy else set())
        require({n for n in names if n.casefold().endswith(".exe")}==allowed_exes,"Unexpected executable in release")
        require(not any(n.casefold().endswith((".pem",".key",".pfx",".p12")) for n in names),"Unexpected key material")
        marker=json.loads(z.read("native-build.json"))
        require(marker=={"repository":REPO,"architecture":"native-win-x64","version":VERSION},"Native version marker mismatch")
        require(json.loads(z.read("update-config.json"))==json.loads(CONFIG.read_text(encoding="utf-8")),"Wrong update trust anchor")
        for exe in allowed_exes:
            with z.open(exe) as f:
                require(f.read(2)==b"MZ",f"Invalid Windows PE: {exe}")
        forbidden={"coreclr.dll","hostfxr.dll","hostpolicy.dll","system.private.corelib.dll"}
        require(not any(n.rsplit("/",1)[-1] in forbidden for n in folded),"Unexpected .NET runtime")
        if legacy:
            require({"tools/node.exe","tools/svgo/node_modules/svgo/bin/svgo"}<=names,"Transition runtime missing")
        else:
            require(not any(n.startswith("tools/svgo/") for n in folded),"Unexpected Node runtime")
def transition(directory,old_dir,node_license):
    old=verify_old(old_dir)
    native=directory/NATIVE;validate(native)
    with zipfile.ZipFile(native) as n,zipfile.ZipFile(old) as v0,zipfile.ZipFile(directory/LEGACY,"w",zipfile.ZIP_DEFLATED,compresslevel=9) as out:
        for info in n.infolist():
            if not info.is_dir(): out.writestr(info.filename,n.read(info))
        for info in v0.infolist():
            if not info.is_dir() and (info.filename=="tools/node.exe" or info.filename.startswith("tools/svgo/")):
                out.writestr(info.filename,v0.read(info))
        out.write(node_license,"tools/licenses/legacy-node-LICENSE.txt")
        out.writestr("tools/legacy-transition.txt","Legacy v0.9.6 updater compatibility only. Native program does not execute Node.js or SVGO. A subsequent native update replaces the installation with the compact package. For a new install, use ImageOptimWin-native-win-x64.zip.\n")
    validate(directory/LEGACY,legacy=True)
    print("Native and one-time legacy transition ZIP bytes:",native.stat().st_size,(directory/LEGACY).stat().st_size,flush=True)
def sign(directory,key_file,config=CONFIG):
    key=serialization.load_pem_private_key(key_file.read_bytes(),password=None)
    pub=public_key(config)
    require(key.public_key().public_numbers()==pub.public_numbers(),"Private key does not match configured public key")
    for name,manifest,sig in SPECS:
        path=directory/name;validate(path,name==LEGACY)
        m=dict(repository=REPO,tag="v"+VERSION,version=VERSION,archive=name,size=path.stat().st_size,sha256=sha(path))
        raw=(json.dumps(m,sort_keys=True,separators=(",",":"))+"\n").encode()
        (directory/manifest).write_bytes(raw)
        (directory/sig).write_bytes(key.sign(raw,padding.PKCS1v15(),hashes.SHA256()))
    verify(directory,config)
def verify(directory,config=CONFIG):
    key=public_key(config)
    for name,manifest,sig in SPECS:
        path=directory/name;validate(path,name==LEGACY)
        m=verify_signature(directory/manifest,directory/sig,key)
        require(m==dict(repository=REPO,tag="v"+VERSION,version=VERSION,archive=name,size=path.stat().st_size,sha256=sha(path)),"Signed archive mismatch")
    print("Both native and transition RSA signatures and package hashes verified",flush=True)
def test_migration(directory,old_dir,stub):
    # Use the genuine v0.9.6 detached updater EXE from the verified public ZIP.
    # A short-lived surrogate stands in for the old UI process; the actual
    # production native application is launched by the old updater.
    import psutil
    old=verify_old(old_dir);archive=directory/LEGACY;validate(archive,True)
    with tempfile.TemporaryDirectory(prefix="imageoptim-legacy-migration-") as td:
        root=Path(td);install=root/"ImageOptimWin";install.mkdir()
        detached=root/"ImageOptim.Updater.exe"
        with zipfile.ZipFile(old) as z:
            (install/"ImageOptim.Win.exe").write_bytes(z.read("ImageOptim.Win.exe"))
            detached.write_bytes(z.read("ImageOptim.Updater.exe"))
        parent=subprocess.Popen([str(stub.resolve())])
        token=uuid.uuid4().hex
        try:
            args=[str(detached),"--install-dir",str(install),"--archive",str(archive.resolve()),
                  "--sha256",sha(archive),"--parent-pid",str(parent.pid),"--health-token",token,"--version",VERSION]
            r=subprocess.run(args,capture_output=True,timeout=100)
            require(r.returncode==0,f"Real v0.9.6 updater failed: {r.returncode}")
            require(json.loads((install/"native-build.json").read_text())["version"]==VERSION,"Migration version wrong")
            require(len(list(root.glob("ImageOptimWin.backup-*")))==1,"Old directory backup missing")
            with zipfile.ZipFile(archive) as z:
                require(hashlib.sha256((install/"ImageOptim.Win.exe").read_bytes()).digest()==hashlib.sha256(z.read("ImageOptim.Win.exe")).digest(),"Installed main EXE differs")
            print("Real v0.9.6 updater -> actual native GUI startup health confirmation PASS",flush=True)
        finally:
            for proc in psutil.process_iter(["exe"]):
                try:
                    e=proc.info.get("exe")
                    if e and Path(e).resolve().is_relative_to(root.resolve()):
                        proc.terminate()
                        try: proc.wait(5)
                        except psutil.TimeoutExpired: proc.kill();proc.wait(5)
                except (psutil.NoSuchProcess,psutil.AccessDenied): pass
            parent.wait(timeout=10)
def main():
    p=argparse.ArgumentParser()
    p.add_argument("action",choices=["transition","test-migration","sign","verify"])
    p.add_argument("--directory",type=Path,required=True);p.add_argument("--old-dir",type=Path)
    p.add_argument("--node-license",type=Path);p.add_argument("--stub",type=Path)
    p.add_argument("--private-key",type=Path);p.add_argument("--config",type=Path,default=CONFIG)
    a=p.parse_args()
    require(re.fullmatch(r"[1-9][0-9]*\.[0-9]+\.[0-9]+",VERSION),"Invalid native version")
    if a.action=="transition":transition(a.directory,a.old_dir,a.node_license)
    elif a.action=="test-migration":test_migration(a.directory,a.old_dir,a.stub)
    elif a.action=="sign":sign(a.directory,a.private_key,a.config)
    else:verify(a.directory,a.config)
if __name__=="__main__":main()
