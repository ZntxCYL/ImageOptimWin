"""Negative release gate tests; no production key or user files are used."""
import json
from pathlib import Path
import sys
import tempfile
import zipfile

sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from release_tools import CONFIG, EXECUTABLES, LEGACY_LIMIT, NATIVE_LIMIT, REPO, VERSION, validate

def fixture(path, *, legacy=False, extra=None, missing=None):
    files={n:b"MZfixture" for n in EXECUTABLES}
    files["native-build.json"]=json.dumps({"repository":REPO,"architecture":"native-win-x64","version":VERSION})
    files["update-config.json"]=CONFIG.read_bytes()
    if legacy:
        files["tools/node.exe"]=b"MZfixture"
        files["tools/svgo/node_modules/svgo/bin/svgo"]=b"fixture"
    if missing:
        del files[missing]
    if extra:
        files[extra]=b"MZfixture"
    with zipfile.ZipFile(path,"w",zipfile.ZIP_DEFLATED) as z:
        for name,data in files.items():
            z.writestr(name,data)

def rejected(path, legacy, expected):
    try:
        validate(path,legacy)
    except RuntimeError as exc:
        assert expected in str(exc), (expected,str(exc))
    else:
        raise AssertionError(f"Accepted invalid release: {expected}")

with tempfile.TemporaryDirectory(prefix="native-release-gates-") as tmp:
    path=Path(tmp)/"fixture.zip"
    for legacy in (False,True):
        fixture(path,legacy=legacy)
        validate(path,legacy)
        for extra,error in (
            ("NativeUpdateTests.exe","Unexpected executable"),
            ("tools/NativeHealthStub.EXE","Unexpected executable"),
            ("tools/test-private.PEM","Unexpected key material"),
            ("tools/CORECLR.DLL","Unexpected .NET runtime"),
            ("TOOLS/OXIPNG.EXE","Invalid ZIP"),
        ):
            fixture(path,legacy=legacy,extra=extra)
            rejected(path,legacy,error)
        fixture(path,legacy=legacy,missing="tools/cjpeg.exe")
        rejected(path,legacy,"Missing native components")
        fixture(path,legacy=legacy)
        with path.open("r+b") as f:
            f.truncate(LEGACY_LIMIT if legacy else NATIVE_LIMIT)
        rejected(path,legacy,"size target exceeded")
    fixture(path,extra="TOOLS/SVGO/index.js")
    rejected(path,False,"Unexpected Node runtime")
print("Release gate regressions passed",flush=True)
