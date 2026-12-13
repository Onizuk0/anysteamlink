#!/usr/bin/env python3
"""Build native Linux packages for Debian 13 (.deb), Fedora 45 (.rpm), and CachyOS/Arch (.pkg.tar.zst)."""
import gzip
import hashlib
import os
import re
import shutil
import struct
import subprocess
import tempfile
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
BUILD_DIR = REPO_ROOT / "build-linux-pkg"
DIST_DIR = REPO_ROOT / "build" / "dist"

PKG_NAME = "anysteamlink"
PKG_VERSION = "0.2.0~beta2"
PKG_ARCH_VERSION = "0.2.0beta2"
PKG_RELEASE = "1"
SUMMARY = "Steam Remote Play host for Linux (Beta, works alongside Steam)"
DESCRIPTION = (
    "AnySteamLink (Beta) streams your Linux desktop and games to Steam Link clients "
    "over the local network with H.264, HEVC, AV1, and Vulkan PyroWave codecs, "
    "HDR10, YUV 4:4:4, and system tray support, working alongside Steam on the same PC."
)

# Stable host OS / GPU / audio / compositor SONAMEs left to the target distribution
HOST_SONAMES = {
    "ld-linux-x86-64.so.2", "libc.so.6", "libm.so.6", "libpthread.so.0",
    "libdl.so.2", "librt.so.1", "libresolv.so.2", "libutil.so.1",
    "libgcc_s.so.1", "libstdc++.so.6", "libz.so.1",
    "libGL.so.1", "libGLX.so.0", "libGLdispatch.so.0", "libEGL.so.1",
    "libgbm.so.1", "libdrm.so.2", "libvulkan.so.1",
    "libva.so.2", "libva-drm.so.2", "libva-x11.so.2", "libvdpau.so.1",
    "libwayland-client.so.0", "libwayland-cursor.so.0", "libwayland-egl.so.1",
    "libxkbcommon.so.0",
    "libX11.so.6", "libX11-xcb.so.1", "libXext.so.6", "libXcursor.so.1",
    "libXfixes.so.3", "libXi.so.6", "libXinerama.so.1", "libXrandr.so.2",
    "libXrender.so.1", "libXss.so.1", "libXxf86vm.so.1", "libXau.so.6",
    "libXdmcp.so.6", "libxcb.so.1", "libxcb-shm.so.0", "libxcb-randr.so.0",
    "libxcb-xfixes.so.0", "libxcb-shape.so.0", "libxcb-render.so.0",
    "libxcb-dri2.so.0", "libxcb-dri3.so.0", "libxcb-present.so.0",
    "libxcb-sync.so.1", "libxshmfence.so.1",
    "libpipewire-0.3.so.0", "libpulse.so.0", "libpulse-simple.so.0",
    "libasound.so.2", "libdbus-1.so.3", "libsystemd.so.0", "libudev.so.1",
    "libcap.so.2", "libSDL2-2.0.so.0",
    "libfontconfig.so.1", "libfreetype.so.6", "libexpat.so.1", "libpng16.so.16",
    "libglib-2.0.so.0", "libgobject-2.0.so.0", "libgmodule-2.0.so.0", "libgio-2.0.so.0",
}

POST_INSTALL_SH = """#!/bin/sh
set -e
if command -v setcap >/dev/null 2>&1; then
    setcap cap_net_raw=ep /usr/lib/anysteamlink/bin/asl-discovery 2>/dev/null || true
fi
if command -v modprobe >/dev/null 2>&1; then
    modprobe uinput 2>/dev/null || true
fi
if command -v udevadm >/dev/null 2>&1; then
    udevadm control --reload-rules 2>/dev/null || true
    udevadm trigger --subsystem-match=misc --sysname-match=uinput 2>/dev/null || true
fi
if command -v ufw >/dev/null 2>&1; then
    if LC_ALL=C ufw status 2>/dev/null | grep -q "Status: active"; then
        LC_ALL=C ufw allow 27036/udp comment 'AnySteamLink' >/dev/null 2>&1 || true
        LC_ALL=C ufw allow 27047:27048/udp comment 'AnySteamLink' >/dev/null 2>&1 || true
    fi
fi
if command -v firewall-cmd >/dev/null 2>&1; then
    if firewall-cmd --state >/dev/null 2>&1; then
        firewall-cmd --quiet --add-port=27036/udp --add-port=27047-27048/udp 2>/dev/null || true
        firewall-cmd --quiet --permanent --add-port=27036/udp --add-port=27047-27048/udp 2>/dev/null || true
    fi
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications 2>/dev/null || true
fi
exit 0
"""

POST_REMOVE_SH = """#!/bin/sh
set -e
case "${1:-}" in
    1|2|3|4|5|upgrade|failed-upgrade|abort-install|abort-upgrade|disappear)
        ;;
    *)
        if command -v ufw >/dev/null 2>&1; then
            if LC_ALL=C ufw status 2>/dev/null | grep -q "Status: active"; then
                LC_ALL=C ufw delete allow 27036/udp >/dev/null 2>&1 || true
                LC_ALL=C ufw delete allow 27047:27048/udp >/dev/null 2>&1 || true
            fi
        fi
        if command -v firewall-cmd >/dev/null 2>&1; then
            if firewall-cmd --state >/dev/null 2>&1; then
                firewall-cmd --quiet --remove-port=27036/udp --remove-port=27047-27048/udp 2>/dev/null || true
                firewall-cmd --quiet --permanent --remove-port=27036/udp --remove-port=27047-27048/udp 2>/dev/null || true
            fi
        fi
        ;;
esac
if command -v udevadm >/dev/null 2>&1; then
    udevadm control --reload-rules 2>/dev/null || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications 2>/dev/null || true
fi
exit 0
"""

UDEV_RULE = 'KERNEL=="uinput", SUBSYSTEM=="misc", OPTIONS+="static_node=uinput", TAG+="uaccess"\n'

DESKTOP_ENTRY = """[Desktop Entry]
Type=Application
Name=AnySteamLink
Comment=Stream your desktop and games to Steam Link clients
Comment[ru]=Трансляция рабочего стола и игр на устройства со Steam Link
Exec=anysteamlink
Icon=anysteamlink
Categories=Game;Network;
Terminal=false
StartupWMClass=AnySteamLink
"""


def build_linux_binaries() -> tuple[Path, Path]:
    subprocess.run([
        "cmake", "-S", str(REPO_ROOT), "-B", str(BUILD_DIR), "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=OFF",
        "-DCMAKE_EXE_LINKER_FLAGS=-Wl,-rpath,\\$ORIGIN/../lib -Wl,--disable-new-dtags",
    ], check=True)
    subprocess.run(["cmake", "--build", str(BUILD_DIR), "--target", "anysteamlink", "asl-discovery", "--parallel", "4"],
                   check=True)
    host_bin = BUILD_DIR / "anysteamlink"
    helper_bin = BUILD_DIR / "asl-discovery"
    subprocess.run(["strip", "--strip-unneeded", str(host_bin), str(helper_bin)], check=True)

    # Verify DT_RPATH (transitive) is set on anysteamlink and asl-discovery needs only libc.so.6
    dyn_host = subprocess.check_output(["readelf", "-d", str(host_bin)], text=True)
    if "(RPATH)" not in dyn_host or "$ORIGIN/../lib" not in dyn_host:
        raise RuntimeError(f"Expected transitive DT_RPATH $ORIGIN/../lib on anysteamlink, got:\n{dyn_host}")
    dyn_helper = subprocess.check_output(["readelf", "-d", str(helper_bin)], text=True)
    helper_needed = re.findall(r"NEEDED.*?\[(.*?)\]", dyn_helper)
    if helper_needed != ["libc.so.6"]:
        raise RuntimeError(f"asl-discovery must only depend on libc.so.6 (AT_SECURE under setcap), got: {helper_needed}")
    return host_bin, helper_bin


def populate_stage(stage: Path, host_bin: Path, helper_bin: Path) -> set[str]:
    app_root = stage / "usr/lib/anysteamlink"
    bin_dir = app_root / "bin"
    lib_dir = app_root / "lib"
    usr_bin = stage / "usr/bin"
    apps_dir = stage / "usr/share/applications"
    icon_dir = stage / "usr/share/icons/hicolor/512x512/apps"
    udev_dir = stage / "usr/lib/udev/rules.d"
    mod_dir = stage / "usr/lib/modules-load.d"
    lic_dir = stage / "usr/share/licenses/anysteamlink"

    for d in (bin_dir, lib_dir, usr_bin, apps_dir, icon_dir, udev_dir, mod_dir, lic_dir):
        d.mkdir(parents=True, exist_ok=True)

    shutil.copy2(host_bin, bin_dir / "anysteamlink")
    os.chmod(bin_dir / "anysteamlink", 0o755)
    shutil.copy2(helper_bin, bin_dir / "asl-discovery")
    os.chmod(bin_dir / "asl-discovery", 0o755)

    os.symlink("../lib/anysteamlink/bin/anysteamlink", usr_bin / "anysteamlink")

    shutil.copytree(REPO_ROOT / "assets", bin_dir / "assets")
    dejavu = Path("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf")
    if dejavu.exists():
        shutil.copy2(dejavu, bin_dir / "assets" / "DejaVuSans.ttf")
        dj_lic = Path("/usr/share/doc/fonts-dejavu-core/copyright")
        if dj_lic.exists():
            shutil.copy2(dj_lic, lic_dir / "fonts-dejavu-core")
    noto = Path("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc")
    if noto.exists():
        shutil.copy2(noto, bin_dir / "assets" / "NotoSansCJK-Regular.ttc")
        noto_lic = Path("/usr/share/doc/fonts-noto-cjk/copyright")
        if noto_lic.exists():
            shutil.copy2(noto_lic, lic_dir / "fonts-noto-cjk")

    (apps_dir / "anysteamlink.desktop").write_text(DESKTOP_ENTRY, encoding="utf-8")
    (udev_dir / "70-anysteamlink.rules").write_text(UDEV_RULE, encoding="utf-8")
    (mod_dir / "anysteamlink.conf").write_text("uinput\n", encoding="utf-8")

    shutil.copy2(REPO_ROOT / "assets/ico_desktop_512_512.png", icon_dir / "anysteamlink.png")
    os.chmod(icon_dir / "anysteamlink.png", 0o644)

    env = dict(os.environ, LC_ALL="C")
    ldd_out = subprocess.check_output(["ldd", str(bin_dir / "anysteamlink")], env=env, text=True)
    resolved = dict(re.findall(r"(\S+) => (/\S+)", ldd_out))

    pending = [bin_dir / "anysteamlink"]
    visited = set()
    host_required = set()
    while pending:
        cur = pending.pop()
        dyn = subprocess.check_output(["readelf", "-d", str(cur)], env=env, text=True)
        for soname in re.findall(r"NEEDED.*?\[(.*?)\]", dyn):
            if soname in HOST_SONAMES:
                if cur == bin_dir / "anysteamlink" or soname.startswith((
                    "libva", "libvdpau", "libdrm", "libfontconfig", "libfreetype",
                    "libexpat", "libpng16", "libglib", "libgobject", "libgmodule", "libgio",
                )):
                    host_required.add(soname)
                continue
            if soname in visited:
                continue
            visited.add(soname)
            if soname not in resolved:
                raise RuntimeError(f"Unresolved shared library {soname} while packaging {cur}")
            src = Path(resolved[soname]).resolve()
            dst = lib_dir / soname
            shutil.copyfile(src, dst)
            os.chmod(dst, 0o644)
            pending.append(dst)
            try:
                pkg = subprocess.check_output(["dpkg-query", "-S", str(src)], text=True).split(":")[0]
                cfile = Path("/usr/share/doc") / pkg / "copyright"
                if cfile.exists():
                    shutil.copyfile(cfile, lic_dir / pkg)
            except Exception:
                pass

    # Normalize modes
    for root, dirs, files in os.walk(stage):
        for d in dirs:
            p = Path(root) / d
            if not p.is_symlink():
                os.chmod(p, 0o755)
        for f in files:
            p = Path(root) / f
            if not p.is_symlink():
                os.chmod(p, 0o755 if p.parent == bin_dir else 0o644)

    # Verify runtime linkage with ld-linux using only /usr/lib/anysteamlink/lib + system libs
    subprocess.run(["/lib64/ld-linux-x86-64.so.2", "--list", str(bin_dir / "anysteamlink")],
                   env=env, check=True, stdout=subprocess.DEVNULL)
    return host_required


def build_deb(stage: Path, out_deb: Path) -> None:
    with tempfile.TemporaryDirectory() as td:
        deb_root = Path(td) / "deb"
        shutil.copytree(stage, deb_root, symlinks=True)
        debian = deb_root / "DEBIAN"
        debian.mkdir(mode=0o755)

        installed_kb = sum(
            p.lstat().st_size for p in deb_root.rglob("*") if not p.is_dir()
        ) // 1024

        control = f"""Package: {PKG_NAME}
Version: {PKG_VERSION}-{PKG_RELEASE}
Section: games
Priority: optional
Architecture: amd64
Installed-Size: {installed_kb}
Maintainer: AnySteamLink <noreply@localhost>
Depends: libc6, libstdc++6, zlib1g, libsdl2-2.0-0, libpulse0, libpipewire-0.3-0t64 | libpipewire-0.3-0, libdbus-1-3, libx11-6, libxext6, libva2, libva-drm2, libva-x11-2, libvdpau1, libdrm2, libcap2-bin, libfontconfig1, libfreetype6, libglib2.0-0t64 | libglib2.0-0, libpng16-16t64 | libpng16-16, libexpat1
Recommends: xdg-desktop-portal, pipewire
Description: {SUMMARY}
 {DESCRIPTION}
"""
        (debian / "control").write_text(control, encoding="utf-8")
        (debian / "postinst").write_text(POST_INSTALL_SH, encoding="utf-8")
        (debian / "postrm").write_text(POST_REMOVE_SH, encoding="utf-8")
        os.chmod(debian / "postinst", 0o755)
        os.chmod(debian / "postrm", 0o755)

        subprocess.run(["dpkg-deb", "--root-owner-group", "--build", "-Zxz", str(deb_root), str(out_deb)], check=True)


def build_arch_pkg(stage: Path, out_pkg: Path) -> None:
    with tempfile.TemporaryDirectory() as td:
        arch_root = Path(td) / "pkg"
        shutil.copytree(stage, arch_root, symlinks=True)

        installed_bytes = sum(
            p.lstat().st_size for p in arch_root.rglob("*") if not p.is_dir()
        )
        now = int(time.time())
        deps = [
            "glibc", "gcc-libs", "zlib", "sdl2", "libpulse", "libpipewire",
            "dbus", "libx11", "libxext", "libva", "libvdpau", "libdrm", "libcap",
            "fontconfig", "freetype2", "glib2", "libpng", "expat",
        ]
        pkginfo_lines = [
            f"pkgname = {PKG_NAME}",
            f"pkgbase = {PKG_NAME}",
            f"pkgver = {PKG_ARCH_VERSION}-{PKG_RELEASE}",
            f"pkgdesc = {SUMMARY}",
            "url = https://github.com/Onizuk0/anysteamlink",
            f"builddate = {now}",
            "packager = AnySteamLink Builder <noreply@localhost>",
            f"size = {installed_bytes}",
            "arch = x86_64",
            "license = MIT",
        ] + [f"depend = {d}" for d in deps] + [
            "optdepend = xdg-desktop-portal: Wayland screen capture",
        ]
        (arch_root / ".PKGINFO").write_text("\n".join(pkginfo_lines) + "\n", encoding="utf-8")

        install_script = f"""post_install() {{
{POST_INSTALL_SH.replace('#!/bin/sh', '').replace('exit 0', '').strip()}
}}

post_upgrade() {{
    post_install
}}

post_remove() {{
{POST_REMOVE_SH.replace('#!/bin/sh', '').replace('exit 0', '').strip()}
}}
"""
        (arch_root / ".INSTALL").write_text(install_script, encoding="utf-8")

        top_entries = [".PKGINFO", ".INSTALL"] + sorted(
            p.name for p in arch_root.iterdir() if not p.name.startswith(".")
        )
        subprocess.run([
            "bsdtar", "--uid", "0", "--gid", "0", "--uname", "root", "--gname", "root",
            "-czf", str(arch_root / ".MTREE"),
            "--format=mtree",
            "--options=!all,use-set,type,uid,gid,mode,time,size,md5,sha256,link",
            *top_entries,
        ], cwd=str(arch_root), check=True)

        all_entries = [".PKGINFO", ".INSTALL", ".MTREE"] + [e for e in top_entries if not e.startswith(".")]
        if out_pkg.exists():
            out_pkg.unlink()
        subprocess.run([
            "bsdtar", "--uid", "0", "--gid", "0", "--uname", "root", "--gname", "root",
            "--zstd", "-cf", str(out_pkg), *all_entries,
        ], cwd=str(arch_root), check=True)


def _rpm_pack_header(entries: list[tuple[int, int, bytes, int]], region_tag: int) -> bytes:
    """Build an RPM v4 header with an immutable region tag (62 for signatures, 63 for main header)."""
    # RPM types: 3=INT16, 4=INT32, 6=STRING, 7=BIN, 8=STRING_ARRAY, 9=I18NSTRING
    ALIGNMENT = {3: 2, 4: 4, 6: 1, 7: 1, 8: 1, 9: 1}
    entries = sorted(entries, key=lambda x: x[0])
    data = bytearray()
    idx_records = []
    for tag, rtype, raw, count in entries:
        align = ALIGNMENT[rtype]
        while len(data) % align != 0:
            data.append(0)
        idx_records.append((tag, rtype, len(data), count))
        data.extend(raw)

    region_offset = len(data)
    total_entries = len(idx_records) + 1
    trailer = struct.pack(">iiiI", region_tag, 7, -(total_entries * 16), 16)
    data.extend(trailer)

    header = bytearray(b"\x8e\xad\xe8\x01\x00\x00\x00\x00")
    header.extend(struct.pack(">II", total_entries, len(data)))
    header.extend(struct.pack(">IIii", region_tag, 7, region_offset, 16))
    for tag, rtype, off, count in idx_records:
        header.extend(struct.pack(">IIII", tag, rtype, off, count))
    header.extend(data)
    return bytes(header)


def _cpio_newc_entry(name: str, ino: int, mode: int, mtime: int, body: bytes) -> bytes:
    namesize = len(name.encode("utf-8")) + 1
    hdr = (
        "070701"
        f"{ino:08x}{mode:08x}{0:08x}{0:08x}{1:08x}{mtime:08x}"
        f"{len(body):08x}{0:08x}{1:08x}{0:08x}{0:08x}{namesize:08x}{0:08x}"
    ).encode("ascii")
    out = bytearray(hdr)
    out.extend(name.encode("utf-8") + b"\x00")
    while len(out) % 4 != 0:
        out.append(0)
    out.extend(body)
    while len(out) % 4 != 0:
        out.append(0)
    return bytes(out)


def build_rpm(stage: Path, host_required: set[str], out_rpm: Path) -> None:
    now = int(time.time())
    owned_dir_prefixes = ("/usr/lib/anysteamlink", "/usr/share/licenses/anysteamlink")

    records = []
    ino = 1
    for p in sorted(stage.rglob("*")):
        rel = "/" + p.relative_to(stage).as_posix()
        st = p.lstat()
        if p.is_symlink():
            target = os.readlink(p)
            records.append((rel, ino, 0o120777, len(target.encode("utf-8")), b"", target, ""))
            ino += 1
        elif p.is_dir():
            if any(rel == pref or rel.startswith(pref + "/") for pref in owned_dir_prefixes):
                records.append((rel, ino, 0o040755, 0, b"", "", ""))
                ino += 1
        elif p.is_file():
            body = p.read_bytes()
            mode = 0o100755 if (st.st_mode & 0o111) else 0o100644
            digest = hashlib.sha256(body).hexdigest()
            records.append((rel, ino, mode, len(body), body, "", digest))
            ino += 1

    # Build newc CPIO payload with ./ prefix (PayloadFilesHavePrefix)
    cpio_raw = bytearray()
    for rel, r_ino, mode, _, body, linkto, _ in records:
        payload_bytes = linkto.encode("utf-8") if linkto else body
        cpio_raw.extend(_cpio_newc_entry("." + rel, r_ino, mode, now, payload_bytes))
    cpio_raw.extend(_cpio_newc_entry("TRAILER!!!", 0, 0, 0, b""))
    uncomp_cpio = bytes(cpio_raw)
    comp_cpio = gzip.compress(uncomp_cpio, compresslevel=9, mtime=0)

    payload_sha256 = hashlib.sha256(comp_cpio).hexdigest()
    payload_alt_sha256 = hashlib.sha256(uncomp_cpio).hexdigest()
    installed_size = sum(r[3] for r in records if not r[5])

    dirnames = []
    dir_map = {}
    dirindexes = []
    basenames = []
    for rel, *_ in records:
        parent = os.path.dirname(rel)
        if not parent.endswith("/"):
            parent += "/"
        base = os.path.basename(rel)
        if parent not in dir_map:
            dir_map[parent] = len(dirnames)
            dirnames.append(parent)
        dirindexes.append(dir_map[parent])
        basenames.append(base)

    # RPM dependency flags
    RPMSENSE_LESS = 0x02
    RPMSENSE_EQUAL = 0x08
    RPMSENSE_POST = 0x200
    RPMSENSE_POSTUN = 0x400
    RPMSENSE_RPMLIB = 0x1000000 | RPMSENSE_LESS | RPMSENSE_EQUAL

    reqs = [
        ("/bin/sh", RPMSENSE_POST | RPMSENSE_POSTUN, ""),
        ("rpmlib(CompressedFileNames)", RPMSENSE_RPMLIB, "3.0.4-1"),
        ("rpmlib(FileDigests)", RPMSENSE_RPMLIB, "4.6.0-1"),
        ("rpmlib(PayloadFilesHavePrefix)", RPMSENSE_RPMLIB, "4.0-1"),
        ("/usr/sbin/setcap", 0, ""),
    ]
    for soname in sorted(host_required):
        if soname == "ld-linux-x86-64.so.2":
            continue
        reqs.append((f"{soname}()(64bit)", 0, ""))
    reqs.sort(key=lambda x: x[0])

    def s_cstr(v: str) -> bytes:
        return v.encode("utf-8") + b"\x00"

    def s_arr(vals: list[str]) -> tuple[bytes, int]:
        return b"".join(v.encode("utf-8") + b"\x00" for v in vals), len(vals)

    def u16_arr(vals: list[int]) -> tuple[bytes, int]:
        return struct.pack(f">{len(vals)}H", *vals), len(vals)

    def i32_arr(vals: list[int]) -> tuple[bytes, int]:
        return struct.pack(f">{len(vals)}I", *vals), len(vals)

    n = len(records)
    main_entries = [
        (100, 8, *s_arr(["C"])),
        (1000, 6, s_cstr(PKG_NAME), 1),
        (1001, 6, s_cstr(PKG_VERSION), 1),
        (1002, 6, s_cstr(PKG_RELEASE), 1),
        (1004, 9, s_cstr(SUMMARY), 1),
        (1005, 9, s_cstr(DESCRIPTION), 1),
        (1006, 4, *i32_arr([now])),
        (1007, 6, s_cstr("localhost"), 1),
        (1009, 4, *i32_arr([installed_size])),
        (1014, 6, s_cstr("MIT AND LGPL-2.1-or-later AND GPL-2.0-or-later"), 1),
        (1016, 9, s_cstr("Applications/Internet"), 1),
        (1021, 6, s_cstr("linux"), 1),
        (1022, 6, s_cstr("x86_64"), 1),
        (1024, 6, s_cstr(POST_INSTALL_SH), 1),
        (1026, 6, s_cstr(POST_REMOVE_SH), 1),
        (1028, 4, *i32_arr([r[3] for r in records])),
        (1030, 3, *u16_arr([r[2] for r in records])),
        (1033, 3, *u16_arr([0] * n)),
        (1034, 4, *i32_arr([now] * n)),
        (1035, 8, *s_arr([r[6] for r in records])),
        (1036, 8, *s_arr([r[5] for r in records])),
        (1037, 4, *i32_arr([0] * n)),
        (1039, 8, *s_arr(["root"] * n)),
        (1040, 8, *s_arr(["root"] * n)),
        (1047, 8, *s_arr([PKG_NAME, f"{PKG_NAME}(x86-64)"])),
        (1048, 4, *i32_arr([r[1] for r in reqs])),
        (1049, 8, *s_arr([r[0] for r in reqs])),
        (1050, 8, *s_arr([r[2] for r in reqs])),
        (1085, 6, s_cstr("/bin/sh"), 1),
        (1087, 6, s_cstr("/bin/sh"), 1),
        (1095, 4, *i32_arr([1] * n)),
        (1096, 4, *i32_arr([r[1] for r in records])),
        (1097, 8, *s_arr([""] * n)),
        (1112, 4, *i32_arr([RPMSENSE_EQUAL, RPMSENSE_EQUAL])),
        (1113, 8, *s_arr([f"{PKG_VERSION}-{PKG_RELEASE}", f"{PKG_VERSION}-{PKG_RELEASE}"])),
        (1116, 4, *i32_arr(dirindexes)),
        (1117, 8, *s_arr(basenames)),
        (1118, 8, *s_arr(dirnames)),
        (1124, 6, s_cstr("cpio"), 1),
        (1125, 6, s_cstr("gzip"), 1),
        (1126, 6, s_cstr("9"), 1),
        (1132, 6, s_cstr("x86_64-redhat-linux-gnu"), 1),
        (5011, 4, *i32_arr([8])),
        (5062, 6, s_cstr("utf-8"), 1),
        (5092, 8, *s_arr([payload_sha256])),
        (5093, 4, *i32_arr([8])),
        (5097, 8, *s_arr([payload_alt_sha256])),
    ]
    main_hdr = _rpm_pack_header(main_entries, region_tag=63)

    hdr_sha256 = hashlib.sha256(main_hdr).hexdigest()
    hdr_sha1 = hashlib.sha1(main_hdr).hexdigest()
    md5_digest = hashlib.md5(main_hdr + comp_cpio).digest()
    total_hdr_plus_payload = len(main_hdr) + len(comp_cpio)

    sig_entries = [
        (269, 6, s_cstr(hdr_sha1), 1),       # RPMSIGTAG_SHA1 (RPMTAG_SHA1HEADER)
        (273, 6, s_cstr(hdr_sha256), 1),     # RPMSIGTAG_SHA256 (RPMTAG_SHA256HEADER)
        (1000, 4, *i32_arr([total_hdr_plus_payload])),  # RPMSIGTAG_SIZE
        (1004, 7, md5_digest, 16),           # RPMSIGTAG_MD5
        (1007, 4, *i32_arr([len(uncomp_cpio)])),        # RPMSIGTAG_PAYLOADSIZE
    ]
    sig_hdr = bytearray(_rpm_pack_header(sig_entries, region_tag=62))
    while len(sig_hdr) % 8 != 0:
        sig_hdr.append(0)

    lead_name = f"{PKG_NAME}-{PKG_VERSION}-{PKG_RELEASE}".encode("ascii")[:65]
    lead_name = lead_name + b"\x00" * (66 - len(lead_name))
    lead = struct.pack(">4sBBhh66shh16s", b"\xed\xab\xee\xdb", 3, 0, 0, 1, lead_name, 1, 5, b"\x00" * 16)
    assert len(lead) == 96

    with open(out_rpm, "wb") as f:
        f.write(lead)
        f.write(sig_hdr)
        f.write(main_hdr)
        f.write(comp_cpio)


def main() -> None:
    DIST_DIR.mkdir(parents=True, exist_ok=True)
    host_bin, helper_bin = build_linux_binaries()
    with tempfile.TemporaryDirectory() as td:
        stage = Path(td) / "stage"
        host_req = populate_stage(stage, host_bin, helper_bin)

        deb_out = DIST_DIR / f"{PKG_NAME}_{PKG_VERSION}-{PKG_RELEASE}_amd64.deb"
        rpm_out = DIST_DIR / f"{PKG_NAME}-{PKG_VERSION}-{PKG_RELEASE}.x86_64.rpm"
        arch_out = DIST_DIR / f"{PKG_NAME}-{PKG_ARCH_VERSION}-{PKG_RELEASE}-x86_64.pkg.tar.zst"

        print("Building Debian 13 .deb package...")
        build_deb(stage, deb_out)
        print("Building Fedora 45 .rpm package...")
        build_rpm(stage, host_req, rpm_out)
        print("Building CachyOS / Arch .pkg.tar.zst package...")
        build_arch_pkg(stage, arch_out)

        for pkg in (deb_out, rpm_out, arch_out):
            print(f"Built {pkg.name} ({pkg.stat().st_size / (1024*1024):.1f} MiB)")


if __name__ == "__main__":
    main()
