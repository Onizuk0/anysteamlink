#!/usr/bin/env python3
"""Cross-compile AnySteamLink.exe, asl-discovery-svc.exe, Uninstall.exe, and AnySteamLink-Setup-x64.exe on Linux."""
import io
import os
import re
import shutil
import struct
import subprocess
import tarfile
import urllib.request
import zipfile
from pathlib import Path

BASE_URL = "https://repo.msys2.org/mingw/mingw64"
REPO_ROOT = Path(__file__).resolve().parents[2]
SCRATCH_CACHE = Path("/home/ixenet/.gemini/antigravity/brain/c11dd2a0-cd22-4604-bb89-ab6d56f57fab/scratch")
WORK_ROOT = SCRATCH_CACHE if (SCRATCH_CACHE / "win-pkgs").exists() else (REPO_ROOT / "build" / "win64-cross")
PKG_DIR = WORK_ROOT / ("win-pkgs" if (WORK_ROOT / "win-pkgs").exists() else "pkgs")
SYSROOT = WORK_ROOT / ("win-sysroot" if (WORK_ROOT / "win-sysroot").exists() else "sysroot")
PREFIX = SYSROOT / "mingw64"
BUILD_DIR = WORK_ROOT / "build-win64"
DIST_DIR = REPO_ROOT / "build" / "dist"
STAGE_DIR = DIST_DIR / "AnySteamLink-Windows-x64"
ZIP_PATH = DIST_DIR / "AnySteamLink-Windows-x64.zip"
SETUP_EXE = DIST_DIR / "AnySteamLink-Setup-x64.exe"

ROOT_PKGS = [
    "mingw-w64-x86_64-SDL2",
    "mingw-w64-x86_64-SDL2_ttf",
    "mingw-w64-x86_64-ffmpeg",
    "mingw-w64-x86_64-opus",
    "mingw-w64-x86_64-libpng",
    "mingw-w64-x86_64-zlib",
    "mingw-w64-x86_64-mbedtls",
    "mingw-w64-x86_64-zstd",
]

SKIP_PKGS = {
    "mingw-w64-x86_64-vapoursynth",
    "mingw-w64-x86_64-python",
    "mingw-w64-x86_64-ca-certificates",
    "mingw-w64-x86_64-tzdata",
    "mingw-w64-x86_64-frei0r-plugins",
    "mingw-w64-x86_64-opencv",
}

WINDOWS_SYSTEM_DLLS = {
    "advapi32.dll", "avrt.dll", "bcrypt.dll", "bcryptprimitives.dll",
    "cfgmgr32.dll", "combase.dll", "comctl32.dll", "comdlg32.dll",
    "crypt32.dll", "d2d1.dll", "d3d11.dll", "d3d12.dll", "d3d9.dll",
    "dbghelp.dll", "dinput8.dll", "dnsapi.dll", "dsound.dll", "dwmapi.dll",
    "dwrite.dll", "dxgi.dll", "dxva2.dll", "evr.dll", "gdi32.dll",
    "gdiplus.dll", "hid.dll", "imm32.dll", "iphlpapi.dll", "kernel32.dll",
    "kernelbase.dll", "mf.dll", "mfplat.dll", "mfplay.dll", "mfreadwrite.dll",
    "mfuuid.dll", "mmdevapi.dll", "mpr.dll", "msimg32.dll", "msvcrt.dll",
    "mswsock.dll", "ncrypt.dll", "netapi32.dll", "normaliz.dll", "ntdll.dll",
    "ole32.dll", "oleaut32.dll", "opengl32.dll", "powrprof.dll", "psapi.dll",
    "rpcrt4.dll", "secur32.dll", "setupapi.dll", "shcore.dll", "shell32.dll",
    "shlwapi.dll", "ucrtbase.dll", "user32.dll", "userenv.dll", "usp10.dll",
    "uxtheme.dll", "version.dll", "winhttp.dll", "wininet.dll", "winmm.dll",
    "wintrust.dll", "wldap32.dll", "ws2_32.dll", "wsock32.dll", "wtsapi32.dll",
}

STATIC_RUNTIME_FLAGS = ["-static", "-static-libstdc++", "-static-libgcc"]


def is_windows_system_dll(name: str) -> bool:
    low = name.lower()
    return (
        low in WINDOWS_SYSTEM_DLLS
        or low.startswith(("api-ms-win-", "ext-ms-win-", "xinput"))
        or low in ("nvcuda.dll", "opencl.dll", "vulkan-1.dll")
    )


def download(url: str, dest: Path) -> None:
    if dest.exists() and dest.stat().st_size > 0:
        return
    tmp = dest.with_suffix(dest.suffix + ".part")
    req = urllib.request.Request(url, headers={"User-Agent": "AnySteamLink-Build/1.0"})
    with urllib.request.urlopen(req, timeout=60) as resp, open(tmp, "wb") as f:
        while chunk := resp.read(65536):
            f.write(chunk)
    tmp.replace(dest)


def parse_desc(text: str) -> dict:
    sections, current = {}, None
    for raw in text.splitlines():
        line = raw.strip()
        if not line:
            current = None
        elif line.startswith("%") and line.endswith("%"):
            current = line[1:-1]
            sections.setdefault(current, [])
        elif current is not None:
            sections[current].append(line)
    return sections


def ensure_packages() -> None:
    if list(PKG_DIR.glob("*.pkg.tar.zst")):
        return
    PKG_DIR.mkdir(parents=True, exist_ok=True)
    db_path = PKG_DIR / "mingw64.db"
    download(f"{BASE_URL}/mingw64.db", db_path)
    raw_tar = subprocess.check_output(["zstd", "-dc", str(db_path)])
    pkgs, provides = {}, {}
    with tarfile.open(fileobj=io.BytesIO(raw_tar), mode="r:") as tf:
        for member in tf.getmembers():
            if not member.name.endswith("/desc"):
                continue
            f = tf.extractfile(member)
            if not f:
                continue
            info = parse_desc(f.read().decode("utf-8", errors="replace"))
            name = info.get("NAME", [""])[0]
            filename = info.get("FILENAME", [""])[0]
            deps = [re.split(r"[<>=]", d)[0].strip() for d in info.get("DEPENDS", [])]
            if name and filename:
                pkgs[name] = {"filename": filename, "deps": deps}
                provides[name] = name
                for p in info.get("PROVIDES", []):
                    if pname := re.split(r"[<>=]", p)[0].strip():
                        provides[pname] = name

    needed, seen, queue = [], set(), list(ROOT_PKGS)
    while queue:
        pkg_name = provides.get(queue.pop(0), "")
        if not pkg_name or pkg_name in seen or pkg_name in SKIP_PKGS or pkg_name not in pkgs:
            continue
        seen.add(pkg_name)
        needed.append(pkg_name)
        queue.extend(pkgs[pkg_name]["deps"])

    for pkg_name in needed:
        fname = pkgs[pkg_name]["filename"]
        download(f"{BASE_URL}/{fname}", PKG_DIR / fname)


def extract_packages() -> None:
    archives = sorted(PKG_DIR.glob("*.pkg.tar.zst"))
    marker = SYSROOT / ".extracted"
    if marker.exists() and marker.read_text() == str(len(archives)):
        return
    if SYSROOT.exists():
        shutil.rmtree(SYSROOT)
    SYSROOT.mkdir(parents=True, exist_ok=True)
    for arc in archives:
        subprocess.run(["tar", "--zstd", "-xf", str(arc), "-C", str(SYSROOT)], check=True)
    prefix_str = str(PREFIX)
    for p in list(PREFIX.glob("lib/pkgconfig/*.pc")) + list(PREFIX.glob("share/pkgconfig/*.pc")) + list(PREFIX.rglob("*.cmake")):
        txt = p.read_text(encoding="utf-8", errors="replace")
        if "/mingw64" in txt:
            p.write_text(txt.replace("/mingw64", prefix_str), encoding="utf-8")
    marker.write_text(str(len(archives)))


def pe_imports(pe_path: Path) -> list[str]:
    out = subprocess.check_output(["/usr/bin/x86_64-w64-mingw32-objdump", "-p", str(pe_path)], text=True, errors="replace")
    return re.findall(r"DLL Name:\s*(\S+)", out)


def assert_system_only_imports(pe_path: Path) -> None:
    non_sys = [d for d in pe_imports(pe_path) if not is_windows_system_dll(d)]
    if non_sys:
        raise RuntimeError(f"{pe_path.name} has unexpected non-system DLL imports: {non_sys}")


def cross_compile() -> tuple[Path, Path, Path, Path]:
    WORK_ROOT.mkdir(parents=True, exist_ok=True)
    tc_path = WORK_ROOT / "mingw64-toolchain.cmake"
    tc_path.write_text(f"""set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER /usr/bin/x86_64-w64-mingw32-gcc-posix)
set(CMAKE_CXX_COMPILER /usr/bin/x86_64-w64-mingw32-g++-posix)
set(CMAKE_RC_COMPILER /usr/bin/x86_64-w64-mingw32-windres)
set(CMAKE_FIND_ROOT_PATH "{PREFIX}" "/usr/x86_64-w64-mingw32")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_EXE_LINKER_FLAGS "-static-libstdc++ -static-libgcc" CACHE STRING "" FORCE)
""", encoding="utf-8")

    env = dict(os.environ, PKG_CONFIG_LIBDIR=f"{PREFIX}/lib/pkgconfig:{PREFIX}/share/pkgconfig", PKG_CONFIG_PATH="")
    subprocess.run([
        "cmake", "-S", str(REPO_ROOT), "-B", str(BUILD_DIR), "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=OFF",
        f"-DCMAKE_TOOLCHAIN_FILE={tc_path}", f"-DCMAKE_PREFIX_PATH={PREFIX}",
        f"-DZLIB_LIBRARY={PREFIX}/lib/libz.dll.a", f"-DZLIB_INCLUDE_DIR={PREFIX}/include",
        f"-DPNG_LIBRARY={PREFIX}/lib/libpng.dll.a", f"-DPNG_PNG_INCLUDE_DIR={PREFIX}/include",
    ], env=env, check=True)
    subprocess.run(["cmake", "--build", str(BUILD_DIR), "--target", "anysteamlink", "asl-discovery-svc", "--parallel", "4"],
                   env=env, check=True)

    win_pkg = REPO_ROOT / "packaging" / "windows"
    admin_res = BUILD_DIR / "admin.res.obj"
    subprocess.run([
        "/usr/bin/x86_64-w64-mingw32-windres",
        "-I", str(win_pkg),
        str(win_pkg / "admin.rc"),
        "-O", "coff",
        "-o", str(admin_res),
    ], check=True)

    uninstall_exe = BUILD_DIR / "Uninstall.exe"
    subprocess.run([
        "/usr/bin/x86_64-w64-mingw32-g++-posix",
        "-std=c++20", "-O2", "-Wall", "-Wextra", "-municode", "-mwindows",
        str(win_pkg / "uninstaller.cpp"), str(admin_res),
        "-o", str(uninstall_exe),
        *STATIC_RUNTIME_FLAGS,
        "-lshell32", "-lole32", "-ladvapi32", "-luser32",
    ], check=True)

    installer_stub = BUILD_DIR / "installer_stub.exe"
    subprocess.run([
        "/usr/bin/x86_64-w64-mingw32-g++-posix",
        "-std=c++20", "-O2", "-Wall", "-Wextra", "-municode", "-mwindows",
        f"-I{PREFIX}/include",
        str(win_pkg / "installer.cpp"), str(admin_res),
        f"{PREFIX}/lib/libzstd.a",
        "-o", str(installer_stub),
        *STATIC_RUNTIME_FLAGS,
        "-lcomctl32", "-lshell32", "-lole32", "-luuid", "-ladvapi32", "-lgdi32", "-luser32",
    ], check=True)

    host_exe = BUILD_DIR / "AnySteamLink.exe"
    svc_exe = BUILD_DIR / "asl-discovery-svc.exe"
    for pe in (host_exe, svc_exe, uninstall_exe, installer_stub):
        subprocess.run(["/usr/bin/x86_64-w64-mingw32-strip", "--strip-unneeded", str(pe)], check=True)

    for standalone_pe in (svc_exe, uninstall_exe, installer_stub):
        assert_system_only_imports(standalone_pe)

    return host_exe, svc_exe, uninstall_exe, installer_stub


def build_stage_and_installer(host_exe: Path, svc_exe: Path, uninstall_exe: Path, installer_stub: Path) -> None:
    DIST_DIR.mkdir(parents=True, exist_ok=True)
    if STAGE_DIR.exists():
        shutil.rmtree(STAGE_DIR)
    STAGE_DIR.mkdir(parents=True, exist_ok=True)

    shutil.copy2(host_exe, STAGE_DIR / "AnySteamLink.exe")
    shutil.copy2(svc_exe, STAGE_DIR / "asl-discovery-svc.exe")
    shutil.copy2(uninstall_exe, STAGE_DIR / "Uninstall.exe")
    shutil.copytree(REPO_ROOT / "assets", STAGE_DIR / "assets")
    noto_font = Path("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc")
    if noto_font.exists():
        shutil.copy2(noto_font, STAGE_DIR / "assets" / "NotoSansCJK-Regular.ttc")
    noto_lic = Path("/usr/share/doc/fonts-noto-cjk/copyright")
    if noto_lic.exists():
        shutil.copy2(noto_lic, STAGE_DIR / "LICENSE-noto")

    dll_index = {}
    for d in [Path("/usr/x86_64-w64-mingw32/lib"), Path("/usr/lib/gcc/x86_64-w64-mingw32/14-posix"), PREFIX / "bin"]:
        if d.exists():
            for f in d.glob("*.dll"):
                dll_index[f.name.lower()] = f

    pending = [STAGE_DIR / "AnySteamLink.exe"]
    if "sdl3.dll" in dll_index:
        shutil.copy2(dll_index["sdl3.dll"], STAGE_DIR / dll_index["sdl3.dll"].name)
        pending.append(STAGE_DIR / dll_index["sdl3.dll"].name)
    copied = {p.name.lower() for p in pending if p.suffix.lower() == ".dll"}
    missing = set()
    while pending:
        cur = pending.pop()
        for dll in pe_imports(cur):
            low = dll.lower()
            if low in copied or is_windows_system_dll(low):
                continue
            src = dll_index.get(low)
            if not src:
                missing.add(dll)
                continue
            dst = STAGE_DIR / src.name
            shutil.copy2(src, dst)
            copied.add(low)
            pending.append(dst)
    if missing:
        raise RuntimeError(f"Missing required runtime DLLs: {sorted(missing)}")

    if (PREFIX / "share" / "licenses").exists():
        shutil.copytree(PREFIX / "share" / "licenses", STAGE_DIR / "licenses")

    # 1. Build portable ZIP
    tmp_zip = ZIP_PATH.with_suffix(".tmp.zip")
    files = [p for p in sorted(STAGE_DIR.rglob("*")) if p.is_file()]
    with zipfile.ZipFile(tmp_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for path in files:
            zf.write(path, path.relative_to(STAGE_DIR))
    tmp_zip.replace(ZIP_PATH)

    # 2. Build self-extracting native GUI installer AnySteamLink-Setup-x64.exe
    raw_stream = BUILD_DIR / "payload.bin"
    comp_stream = BUILD_DIR / "payload.zst"
    uncomp_bytes = 0
    with open(raw_stream, "wb") as out:
        out.write(struct.pack("<I", len(files)))
        uncomp_bytes += 4
        for path in files:
            rel_utf8 = path.relative_to(STAGE_DIR).as_posix().replace("/", "\\").encode("utf-8")
            data = path.read_bytes()
            hdr = struct.pack("<H", len(rel_utf8)) + rel_utf8 + struct.pack("<Q", len(data))
            out.write(hdr)
            out.write(data)
            uncomp_bytes += len(hdr) + len(data)

    subprocess.run(["zstd", "-19", "-T4", "-f", "-q", str(raw_stream), "-o", str(comp_stream)], check=True)
    comp_data = comp_stream.read_bytes()
    stub_data = installer_stub.read_bytes()
    trailer = struct.pack("<QQ8s", len(comp_data), uncomp_bytes, b"ASLSETUP")

    tmp_setup = SETUP_EXE.with_suffix(".tmp.exe")
    with open(tmp_setup, "wb") as f:
        f.write(stub_data)
        f.write(comp_data)
        f.write(trailer)
    tmp_setup.replace(SETUP_EXE)
    if STAGE_DIR.exists():
        shutil.rmtree(STAGE_DIR)

    print(f"Built {SETUP_EXE} ({SETUP_EXE.stat().st_size / (1024*1024):.1f} MiB) "
          f"and {ZIP_PATH} ({ZIP_PATH.stat().st_size / (1024*1024):.1f} MiB) with {len(copied)} DLLs.")


if __name__ == "__main__":
    ensure_packages()
    extract_packages()
    build_stage_and_installer(*cross_compile())
