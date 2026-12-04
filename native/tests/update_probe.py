"""Native update protocol/installer tests using a throwaway test RSA key.

The production executable is built separately with the original pinned key.
No production release, credentials, user files, or published artifacts are modified.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import uuid
import zipfile
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa, padding

ARCHIVE = "ImageOptimWin-native-win-x64.zip"
MANIFEST = "native-update-manifest.json"
SIG = "native-update-manifest.sig"
REPO = "ZntxCYL/ImageOptimWin"
VERSION=(Path(__file__).resolve().parents[1]/"VERSION").read_text().strip()
parts=VERSION.split("."); NEXT=".".join(parts[:2]+[str(int(parts[2])+1)])
TOOLS = ["oxipng", "pngquant", "jpegoptim", "jpegtran", "gifsicle", "svgm"]

def keygen(root):
    root.mkdir(parents=True, exist_ok=True)
    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    (root / "test-private.pem").write_bytes(key.private_bytes(
        serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
        serialization.NoEncryption()))
    (root / "test-public.pem").write_bytes(key.public_key().public_bytes(
        serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))

def run(exe, *args, success=True):
    p = subprocess.run([str(exe), *(str(x) for x in args)], capture_output=True, timeout=135)
    if (p.returncode == 0) != success:
        raise AssertionError(f"{args}: code={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}")
    return p

def marker(version):
    return json.dumps({"repository": REPO, "version": version, "architecture": "native-win-x64"})

def fixture(key, out, stub, driver, *, unhealthy=False, unsafe=None, version=NEXT):
    out.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out / ARCHIVE, "w", zipfile.ZIP_DEFLATED) as z:
        z.write(stub, "ImageOptim.Win.exe")
        z.write(driver, "ImageOptim.Updater.exe")
        z.writestr("native-build.json", marker(version))
        for engine in TOOLS:
            z.writestr(f"tools/{engine}.exe", b"test-only fake component")
        if unhealthy:
            z.writestr("unhealthy.flag", "test only")
        if unsafe:
            z.writestr(unsafe, "must never be written")
    archive = (out / ARCHIVE).read_bytes()
    m = json.dumps(dict(repository=REPO, version=version, tag="v"+version,
                        archive=ARCHIVE, size=len(archive), sha256=hashlib.sha256(archive).hexdigest()),
                   separators=(",", ":"), sort_keys=True).encode()
    (out / MANIFEST).write_bytes(m)
    (out / SIG).write_bytes(key.sign(m, padding.PKCS1v15(), hashes.SHA256()))

def original(path, stub, driver):
    path.mkdir()
    shutil.copyfile(stub, path / "ImageOptim.Win.exe")
    shutil.copyfile(driver, path / "ImageOptim.Updater.exe")
    (path / "native-build.json").write_text(marker(VERSION), encoding="utf-8")
    (path / "tools").mkdir()
    for engine in TOOLS:
        (path / "tools" / (engine+".exe")).write_bytes(b"test-only old component")

def tests(root, build, app):
    key = serialization.load_pem_private_key((root / "test-private.pem").read_bytes(), password=None)
    driver = (build / "NativeUpdateTests.exe").resolve()
    stub = (build / "NativeHealthStub.exe").resolve()
    # All install and rollback operations take place in disposable fixture directories.
    with tempfile.TemporaryDirectory(prefix="native-update-test-") as tmp:
        t = Path(tmp)
        out = t / "signed"
        fixture(key, out, stub, driver)
        run(driver, "verify", out/MANIFEST, out/SIG)
        print("RSA signed manifest accepted", flush=True)
        m = out/MANIFEST
        original_manifest = m.read_bytes()
        m.write_bytes(original_manifest.replace(b"ZntxCYL", b"ZntxCYX"))
        run(driver, "verify", m, out/SIG, success=False)
        m.write_bytes(original_manifest)
        sig = out/SIG
        original_sig = sig.read_bytes()
        sig.write_bytes(bytes([original_sig[0]^1])+original_sig[1:])
        run(driver, "verify", m, sig, success=False)
        sig.write_bytes(original_sig)
        print("Tampered manifest and signature rejected", flush=True)
        stage = t/"stage"
        run(driver,"extract",m,sig,out/ARCHIVE,stage)
        assert (stage/"native-build.json").is_file()
        archive = out/ARCHIVE
        data = archive.read_bytes()
        archive.write_bytes(data+b"bad")
        run(driver,"extract",m,sig,archive,t/"bad-hash",success=False)
        archive.write_bytes(data)
        for i, path in enumerate(["../escape.txt","tools/../../escape.txt","C:/escape.txt","tools/bad:stream","tools/NUL.txt","TOOLS/OXIPNG.EXE"]):
            bad = t/f"unsafe-{i}"
            fixture(key,bad,stub,driver,unsafe=path)
            rejected=t/f"rejected-{i}"
            run(driver,"extract",bad/MANIFEST,bad/SIG,bad/ARCHIVE,rejected,success=False)
            assert not rejected.exists()
        assert not (t/"escape.txt").exists()
        print("ZIP hash, traversal, reserved paths and case duplicates rejected", flush=True)
        updates = Path(os.environ["LOCALAPPDATA"])/"ImageOptimWin"/"updates"
        updates.mkdir(parents=True, exist_ok=True)
        for unhealthy in [False,True]:
            install=t/("old-fail" if unhealthy else "old-ok")
            original(install,stub,driver)
            work=updates/("native-"+uuid.uuid4().hex)
            try:
                fixture(key,work,stub,driver,unhealthy=unhealthy)
                copied=work/"NativeUpdateTests.exe"
                shutil.copyfile(driver,copied)
                parent=subprocess.Popen([str(install/"ImageOptim.Win.exe")],cwd=install)
                run(copied,"install",install,work,parent.pid,uuid.uuid4().hex,success=not unhealthy)
                parent.wait(timeout=10)
                actual=json.loads((install/"native-build.json").read_text(encoding="utf-8"))["version"]
                assert actual==(VERSION if unhealthy else NEXT), actual
                if not unhealthy: assert len(list(t.glob("old-ok.backup-*")))==1
                print("Startup failure rollback PASS" if unhealthy else "Signed directory swap and health confirmation PASS",flush=True)
            finally:
                time.sleep(1.5)
                shutil.rmtree(work,ignore_errors=True)
    # CI runner's settings directory only; preserve any preexisting file.
    settings=Path(os.environ["LOCALAPPDATA"])/"ImageOptimWin"/"settings.json"
    settings.parent.mkdir(parents=True,exist_ok=True)
    previous=settings.read_bytes() if settings.exists() else None
    try:
        obj=dict(ThemeMode="Dark",EnableLossy=False,PngQuality=73,JpegQuality=91,
                 UseSvgo=False,UseOxipng=False,StripPngMetadata=True,
                 StripJpegMetadata=False,PreserveTimestamps=True,OptimizationLevel=3,
                 UnknownFutureField="preserved")
        settings.write_text(json.dumps(obj),encoding="utf-8")
        run(app,"--settings-roundtrip-test")
        actual=json.loads(settings.read_text(encoding="utf-8"))
        assert all(actual.get(k)==v for k,v in obj.items()), actual
        print("Legacy settings roundtrip PASS",flush=True)
    finally:
        if previous is None: settings.unlink(missing_ok=True)
        else: settings.write_bytes(previous)
    print("All native update regressions passed",flush=True)

if __name__ == "__main__":
    root=Path(sys.argv[2]).resolve()
    if sys.argv[1]=="keygen": keygen(root)
    elif sys.argv[1]=="test": tests(root,Path(sys.argv[3]).resolve(),Path(sys.argv[4]).resolve())
    else: raise SystemExit("expected keygen or test")
