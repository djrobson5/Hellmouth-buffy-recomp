#!/usr/bin/env python3
"""Audits the Android APK: it must hold no file made from the player's game, and nothing that names the machine it was built on, and it must be the
app that tools/android/package_android.sh describes. Run by that script on the APK it made; fails (exit 1) after listing every problem. The Android
counterpart of tools/audit_mac_package.py and tools/audit_windows_package.py.

    audit_android_package.py <apk> --xbe <assets/Default.xbe> --generated <generated/game> --version <x.y.z>
                             (--release | --debug-signed) [--allow-debuggable]
                             [--build-tools <folder>] [--llvm-bin <folder>] [--java-home <folder>] [--repo <this repo>]

What it checks:
  1. the manifest: the package is org.xboxsdk.t<title id> (the title id of src/common/game_info.cpp), versionName is the release's version and
     versionCode is major * 1,000,000 + minor * 1,000 + patch, the label is the game's short title, minSdk is 30, targetSdk is the one of the manifest
     template (tools/android/app/AndroidManifest.xml.in), the app is NOT debuggable (unless --allow-debuggable: a test build), allowBackup is false,
     extractNativeLibs is true, the permissions are the one it needs, its two activities are the game's twins (only GameA exported, and the only
     intent filter), the shortcut's trampoline GameShortcut (not exported, default process), and there is no service, receiver, provider or activity alias
  2. the files are exactly the allowed ones (a list below): nothing else, and none missing; every file is listed with its size. No META-INF (the
     signature is a signing block, not files), resources.arsc stored uncompressed, and the archive aligned (zipalign -c -P 16)
  3. none has a name of a game derived file (generated code, the game's library Buffy.so, an .xbe, .iso, .xpr and the like, the pictures made at the
     first start from the disc)
  4. the libraries are exactly the six: libmain.so, libSDL3.so and the four programs; each is an arm64 ELF, every LOAD segment aligned to 16 KB
     (a device with 16 KB pages loads nothing else); the programs are PIE executables, and each library needs only the system's libraries and the APK's
  5. libmain.so is the runtime with NO game code: it exports SDL_main, has no symbol whose name holds one of the recompiler's tables (X86FuncMappings,
     X86GameCodeStamp...), ends in __imp__sub_ and eight hex digits (a recompiled body; the runtime's own _ZL...__imp__sub_..._slot locals do not),
     or holds x86_recomp; the overrides.txt of the assets is exactly its sub_ functions; it holds the release's version
  6. none holds the game's code or data: 256 windows of bytes from the game's xbe and 64 lines of the generated C++ are looked for in every file
     (the game's code is made on the phone from the player's disc; nothing of it is built here)
  7. none names the machine or the user that built it (/Users/<name>/, the home folder, the user name, the e-mail's name, the host's name)
  8. the launcher icon is the plain one tools/make_android_icon.py draws (the pictures are drawn again here and compared, byte for byte, with the
     APK's own for each density), not one made from the disc; the headers of the assets are the repository's
  9. the signature verifies (apksigner), and the signer is the release certificate pinned in tools/android/release-cert.sha256 (public; never the
     keystore's own, which this script does not read), and not the debug key; with --debug-signed (a test build) it is the debug key, which is what a
     release must never have. --release with --allow-debuggable is refused
"""
import argparse
import atexit
import hashlib
import importlib.util
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

NAME = "[A-Za-z0-9_.+-]+"
LIBS = ["libclang.so", "libbuffy_config.so", "libmain.so", "liblld.so", "libSDL3.so", "libxbe_recomp.so"]
PROGRAMS = ["libclang.so", "liblld.so", "libxbe_recomp.so", "libbuffy_config.so"]
# every file the APK holds
ALLOWED = [
    r"AndroidManifest\.xml", r"classes\.dex", r"resources\.arsc",
    r"res/mipmap-(mdpi|hdpi|xhdpi|xxhdpi|xxxhdpi)(-v4)?/ic_launcher\.png",
    r"lib/arm64-v8a/(" + "|".join(re.escape(l) for l in LIBS) + ")",
    r"assets/compiler/(overrides\.txt|sdk_names\.txt)",
    r"assets/compiler/lib/(libc|libm)\.so",
    r"assets/compiler/include/cpu/(x86_ops\.h|x86_context\.h)",
    r"assets/compiler/include/freestanding/(cmath|cstdint|cstring|limits|type_traits)",
    r"assets/compiler/xdk/4432/layout\.toml",
    r"assets/licenses/" + NAME,
    r"assets/licenses/(llvm|sdl3|glslang|spirv-tools|spirv-headers|vulkan-headers|zydis)/" + NAME,
]
COMPILER_DATA = [
    "assets/compiler/overrides.txt", "assets/compiler/sdk_names.txt", "assets/compiler/lib/libc.so", "assets/compiler/lib/libm.so",
    "assets/compiler/include/cpu/x86_ops.h", "assets/compiler/include/cpu/x86_context.h", "assets/compiler/xdk/4432/layout.toml",
] + ["assets/compiler/include/freestanding/" + n for n in ("cmath", "cstdint", "cstring", "limits", "type_traits")]
REQUIRED = ["AndroidManifest.xml", "classes.dex", "resources.arsc"] + ["lib/arm64-v8a/" + l for l in LIBS] + COMPILER_DATA + [
    "assets/licenses/THIRD_PARTY.txt", "assets/licenses/Hellmouth-LICENSE.txt", "assets/licenses/LiberationSans-OFL.txt",
    "assets/licenses/Exo2-OFL.txt", "assets/licenses/ShareTechMono-OFL.txt", "assets/licenses/SMAA-LICENSE.txt",
] + ["assets/licenses/%s/SOURCE.txt" % c for c in ("llvm", "sdl3", "glslang", "spirv-tools", "spirv-headers", "vulkan-headers", "zydis")]
# what the libraries may need beyond each other: the system's
SYSTEM_LIBS = {"libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so", "libOpenSLES.so", "libGLESv1_CM.so", "libGLESv2.so", "libvulkan.so",
               "libEGL.so"}
# names of what is made from the game, wherever they are
FORBIDDEN_NAMES = re.compile(
    r"(\.xbe|\.iso|\.xpr|\.pak|\.wma|\.wmv|\.obj|\.o|\.lnk|\.dylib|\.dll)$|^(final\.map|game\.toml|image_symbols\.h|exports\.def|imports\.def|code\.lib|"
    r"Buffy\.so|Buffy\.dll|Buffy\.dylib|x86_recomp.*|x86_func_mapping.*|disc_image\.txt|abi_inputs\.txt|game_code_flags\.h"
    r"|Buffy\.ico|Buffy\.png|Buffy\.icns|pictures\.stamp|achievements|icon\.png|\.DS_Store|\._.*)$", re.I)
FORBIDDEN_FOLDERS = {"achievements", "__macosx", "meta-inf"}
# the recompiler's own names: none of them is defined by the runtime
GAME_TABLES = ["X86FuncMappings", "X86Continuations", "X86CodeBase", "X86CodeEnd", "X86EntryPoint", "X86GameCodeStamp"]
RECOMPILED_BODY = re.compile(r"__imp__sub_[0-9A-Fa-f]{8}$")   # (a runtime's own local, _ZL...__imp__sub_..._slot, ends otherwise)
DEBUG_DN = re.compile(r"CN=Android Debug", re.I)


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def run(cmd, env=None):
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env)
    return p.returncode, p.stdout


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def newest(folder):
    names = sorted(os.listdir(folder), key=lambda s: [int(x) if x.isdigit() else 0 for x in re.split(r"[.\-]", s)])
    return os.path.join(folder, names[-1])


def parse_xmltree(text):
    """aapt2 dump xmltree -> a list of (depth, element, {attribute: value}) in document order."""
    out = []
    for line in text.splitlines():
        m = re.match(r"^( *)E: (\S+)", line)
        if m:
            out.append((len(m.group(1)) // 2, m.group(2), {}))
            continue
        m = re.match(r'^ *A: (?:\S*?/res/android:)?([A-Za-z0-9_.:-]+?)(?:\(0x[0-9a-f]+\))?=(.*)$', line)
        if m and out:
            value = m.group(2)
            raw = re.search(r'\(Raw: "(.*)"\)$', value)
            if raw:
                value = raw.group(1)
            elif value.startswith('"') and value.endswith('"'):
                value = value[1:-1]
            out[-1][2][m.group(1)] = value
    return out


def elf_loads(data):
    """(type, machine, [LOAD p_align], has INTERP) of a 64 bit little endian ELF, or None."""
    import struct
    if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        return None
    e_type, e_machine = struct.unpack_from("<HH", data, 16)
    e_phoff, = struct.unpack_from("<Q", data, 32)
    e_phentsize, e_phnum = struct.unpack_from("<HH", data, 54)
    aligns, interp = [], False
    for i in range(e_phnum):
        p_type, _flags, _off, _va, _pa, _fs, _ms, p_align = struct.unpack_from("<IIQQQQQQ", data, e_phoff + i * e_phentsize)
        if p_type == 1:
            aligns.append(p_align)
        elif p_type == 3:
            interp = True
    return e_type, e_machine, aligns, interp


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("apk")
    ap.add_argument("--xbe", required=True)
    ap.add_argument("--generated", required=True)
    ap.add_argument("--version", required=True)
    ap.add_argument("--release", action="store_true")
    ap.add_argument("--debug-signed", action="store_true")
    ap.add_argument("--allow-debuggable", action="store_true")
    ap.add_argument("--build-tools")
    ap.add_argument("--llvm-bin")
    ap.add_argument("--java-home")
    ap.add_argument("--repo", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    a = ap.parse_args()
    apk = os.path.abspath(a.apk)
    repo = os.path.abspath(a.repo)
    home = os.path.expanduser("~")
    sdk = os.environ.get("ANDROID_SDK", os.path.join(home, "Library/Android/sdk"))
    bt = a.build_tools or newest(os.path.join(sdk, "build-tools"))
    ndk = os.environ.get("NDK", newest(os.path.join(sdk, "ndk")))
    llvm = a.llvm_bin or os.path.join(ndk, "toolchains/llvm/prebuilt/darwin-x86_64/bin")
    java_home = a.java_home or os.environ.get("JAVA_HOME") or "/Applications/Android Studio.app/Contents/jbr/Contents/Home"
    problems = []
    if a.release == a.debug_signed:
        print("give either --release (a release, signed by the certificate pinned in tools/android/release-cert.sha256) or --debug-signed (a test build with the debug key)")
        return 2
    if a.release and a.allow_debuggable:
        print("--allow-debuggable is for a test build: it is refused with --release")
        return 2
    release_cert = None
    if a.release:
        try:
            with open(os.path.join(repo, "tools", "android", "release-cert.sha256"), encoding="ascii") as fh:
                pinned = "".join(l for l in fh.read().splitlines() if not l.lstrip().startswith("#")).replace(":", "").strip().lower()
        except OSError:
            pinned = ""
        if not re.fullmatch(r"[0-9a-f]{64}", pinned):
            print("no pinned release certificate: tools/android/release-cert.sha256 is missing or holds no SHA-256 (see tools/android/package_android.sh --print-release-cert)")
            return 2
        release_cert = pinned

    mac = load_module("audit_mac_package", os.path.join(repo, "tools", "audit_mac_package.py"))
    info = open(os.path.join(repo, "src", "common", "game_info.cpp"), encoding="utf-8").read()
    title_id = re.search(r"\.title_id = 0x([0-9A-Fa-f]{8})", info).group(1).lower()
    short = re.search(r'\.short_title = L"([^"]*)"', info).group(1)
    major, minor, patch = (int(x) for x in a.version.split("."))
    want_code = major * 1000000 + minor * 1000 + patch

    # 1. the manifest
    rc, badging = run([os.path.join(bt, "aapt2"), "dump", "badging", apk])
    if rc != 0:
        print("aapt2 dump badging failed:\n" + badging)
        return 1
    rc, tree_text = run([os.path.join(bt, "aapt2"), "dump", "xmltree", "--file", "AndroidManifest.xml", apk])
    tree = parse_xmltree(tree_text)
    el = {}
    for _, name, attrs in tree:
        el.setdefault(name, []).append(attrs)
    man = el.get("manifest", [{}])[0]
    app = el.get("application", [{}])[0]
    sdk_el = el.get("uses-sdk", [{}])[0]
    with open(os.path.join(repo, "tools", "android", "app", "AndroidManifest.xml.in"), encoding="utf-8") as fh:
        want_target = re.search(r'android:targetSdkVersion="(\d+)"', fh.read()).group(1)
    print("manifest: package %s, versionName %s, versionCode %s, label %s, minSdk %s, targetSdk %s, debuggable %s, extractNativeLibs %s" %
          (man.get("package"), man.get("versionName"), man.get("versionCode"), app.get("label"), sdk_el.get("minSdkVersion"),
           sdk_el.get("targetSdkVersion"), app.get("debuggable", "(not set)"), app.get("extractNativeLibs", "(not set)")))
    want = [("package", man.get("package"), "org.xboxsdk.t" + title_id), ("versionName", man.get("versionName"), a.version),
            ("versionCode", man.get("versionCode"), str(want_code)), ("the label", app.get("label"), short),
            ("minSdkVersion", sdk_el.get("minSdkVersion"), "30"), ("targetSdkVersion", sdk_el.get("targetSdkVersion"), want_target),
            ("allowBackup", app.get("allowBackup"), "false"), ("extractNativeLibs", app.get("extractNativeLibs"), "true")]
    for what, have, wanted in want:
        if have != wanted:
            problems.append("manifest: %s is %r, wanted %r" % (what, have, wanted))
    if app.get("debuggable", "false") != "false" and not a.allow_debuggable:
        problems.append("the app is debuggable (android:debuggable=%s): a release is not" % app.get("debuggable"))
    perms = sorted(p.get("name") for p in el.get("uses-permission", []))
    if perms != ["android.permission.VIBRATE"]:
        problems.append("manifest: the permissions are %s, wanted android.permission.VIBRATE only" % perms)
    acts = {x.get("name"): x for x in el.get("activity", [])}
    for cls, process, exported in (("org.xboxsdk.greenlight.GameA", ":a", "true"), ("org.xboxsdk.greenlight.GameB", ":b", "false")):
        x = acts.get(cls)
        if x is None or x.get("process") != process or x.get("exported") != exported:
            problems.append("manifest: activity %s should be in process %s, exported=%s (found %s)" % (cls, process, exported, x))
    x = acts.get("org.xboxsdk.greenlight.GameShortcut")  # the home-screen shortcut's trampoline: the app's own, in its default process
    if x is None or x.get("process") is not None or x.get("exported") != "false":
        problems.append("manifest: activity org.xboxsdk.greenlight.GameShortcut should be in the default process, exported=false (found %s)" % x)
    if set(acts) != {"org.xboxsdk.greenlight.GameA", "org.xboxsdk.greenlight.GameB", "org.xboxsdk.greenlight.GameShortcut"}:
        problems.append("manifest: the activities are %s" % sorted(acts))
    for component in ("service", "receiver", "provider", "activity-alias"):
        if el.get(component):
            problems.append("manifest: has %d <%s> element(s) (%s): the app has none" % (len(el[component]), component, ", ".join(sorted(x.get("name", "?") for x in el[component]))))
    if len(el.get("intent-filter", [])) != 1:
        problems.append("manifest: %d intent filters, wanted the launcher's one only" % len(el.get("intent-filter", [])))
    if not re.search(r"^launchable-activity: name='org\.xboxsdk\.greenlight\.GameA'", badging, re.M):
        problems.append("the launcher's activity is not GameA")
    if re.search(r"^application-debuggable", badging, re.M) and not a.allow_debuggable:
        problems.append("aapt2 badging says application-debuggable")

    # 2. the files
    z = zipfile.ZipFile(apk)
    infos = [i for i in z.infolist() if not i.is_dir()]
    files = sorted(i.filename for i in infos)
    print("files in %s:" % apk)
    total = 0
    for i in sorted(infos, key=lambda i: i.filename):
        total += i.file_size
        print("  %12d  %s" % (i.file_size, i.filename))
    print("  %12d  total, %d files" % (total, len(files)))
    allowed = re.compile("^(?:" + "|".join(ALLOWED) + ")$")
    for f in files:
        if not allowed.match(f):
            problems.append("not an allowed file: " + f)
    for f in REQUIRED:
        if f not in files:
            problems.append("missing: " + f)
    for i in infos:
        if i.filename == "resources.arsc" and i.compress_type != zipfile.ZIP_STORED:
            problems.append("resources.arsc is compressed (an app that targets Android 11 or later needs it stored)")
    rc, out = run([os.path.join(bt, "zipalign"), "-c", "-P", "16", "4", apk])
    print("zipalign -c -P 16 4: %s" % ("aligned" if rc == 0 else "NOT aligned"))
    if rc != 0:
        problems.append("the archive is not aligned (zipalign -c -P 16 4): " + out.strip()[-200:])

    # 3. names
    for f in files:
        base = os.path.basename(f)
        if f.startswith("assets/licenses/") and f.endswith("THIRD_PARTY.txt"):
            continue
        if FORBIDDEN_NAMES.search(base) and not (f.startswith("lib/") or f.startswith("assets/compiler/lib/")):
            problems.append("a name of something made from the game: " + f)
        elif FORBIDDEN_FOLDERS & {part.lower() for part in f.split("/")[:-1]}:
            problems.append("in a folder of something made from the game: " + f)

    data = {f: z.read(f) for f in files}
    tmp = tempfile.mkdtemp(prefix="audit-android-")
    atexit.register(shutil.rmtree, tmp, True)
    paths = {}
    for l in LIBS:
        f = "lib/arm64-v8a/" + l
        if f in data:
            paths[l] = os.path.join(tmp, l)
            with open(paths[l], "wb") as fh:
                fh.write(data[f])

    # 4. the libraries
    for l in LIBS:
        f = "lib/arm64-v8a/" + l
        if f not in data:
            continue
        elf = elf_loads(data[f])
        if elf is None:
            problems.append("%s is not a 64 bit ELF file" % f)
            continue
        e_type, e_machine, aligns, interp = elf
        bad = sorted({hex(x) for x in aligns if x != 0x4000})
        print("%-22s machine %d, type %d, LOAD aligns %s%s" % (l, e_machine, e_type, sorted({hex(x) for x in aligns}), ", an executable" if interp else ""))
        if e_machine != 183:
            problems.append("%s is not for arm64 (machine %d)" % (f, e_machine))
        if not aligns:
            problems.append("%s has no LOAD segment" % f)
        if bad:
            problems.append("%s: LOAD segments aligned to %s, not 0x4000 (16 KB): it would not load on a device with 16 KB pages" % (f, ", ".join(bad)))
        if (l in PROGRAMS) != interp:
            problems.append("%s %s" % (f, "has no interpreter: it is not a program" if l in PROGRAMS else "is a program: it should be a shared library"))
        if e_type != 3:
            problems.append("%s is not ET_DYN (PIE or shared)" % f)
        rc, out = run([os.path.join(llvm, "llvm-readelf"), "-d", paths[l]])
        needed = set(re.findall(r"\(NEEDED\)\s+Shared library: \[([^\]]+)\]", out))
        extra = sorted(n for n in needed if n not in SYSTEM_LIBS and n not in LIBS)
        if extra:
            problems.append("%s needs %s, which is neither the system's nor in the APK" % (f, ", ".join(extra)))
        if l in PROGRAMS and needed - {"libc.so", "libm.so", "libdl.so"}:
            problems.append("%s needs %s: a program needs only libc, libm and libdl" % (f, ", ".join(sorted(needed - {"libc.so", "libm.so", "libdl.so"}))))

    # 5. libmain.so: no game code
    libmain = data.get("lib/arm64-v8a/libmain.so", b"")
    if "libmain.so" in paths:
        rc, dyn = run([os.path.join(llvm, "llvm-nm"), "-g", "--defined-only", paths["libmain.so"]])
        rc2, full = run([os.path.join(llvm, "llvm-nm"), "-a", "--defined-only", paths["libmain.so"]])
        if rc != 0 or rc2 != 0:
            problems.append("llvm-nm could not read libmain.so")
        dyn_names = {l.split()[-1] for l in dyn.splitlines() if len(l.split()) == 3}
        all_names = {l.split()[-1] for l in full.splitlines() if len(l.split()) >= 3}
        print("libmain.so: %d global symbols, %d in all" % (len(dyn_names), len(all_names)))
        if "SDL_main" not in dyn_names:
            problems.append("libmain.so does not export SDL_main (SDL's activity finds the game's main by it)")
        tables = sorted(n for n in all_names if any(t in n for t in GAME_TABLES))
        if tables:
            problems.append("libmain.so defines the recompiler's tables (game code): %s" % ", ".join(tables))
        bodies = sorted(n for n in all_names if RECOMPILED_BODY.search(n))
        if bodies:
            problems.append("libmain.so defines recompiled bodies (game code): %d, %s ..." % (len(bodies), ", ".join(bodies[:3])))
        recomp = sorted(n for n in all_names if "x86_recomp" in n.lower())
        if recomp:
            problems.append("libmain.so has names of the recompiler's output: %s" % ", ".join(recomp[:3]))
        overrides = sorted(n for n in dyn_names if re.match(r"^sub_[0-9A-F]{8}$", n))
        listed = sorted(set(data.get("assets/compiler/overrides.txt", b"").decode("utf-8", "replace").split()))
        print("libmain.so's sub_ functions (the runtime's replacements): %d; overrides.txt: %d" % (len(overrides), len(listed)))
        if not overrides or overrides != listed:
            problems.append("assets/compiler/overrides.txt is not exactly the sub_ functions libmain.so defines (%d against %d)" % (len(listed), len(overrides)))
        if ("buffy-port " + a.version).encode() not in libmain:
            problems.append("libmain.so does not hold the version buffy-port %s (an old build?)" % a.version)

    # 6. and 7. the game's code and data, and the machine, looked for in every file
    with open(a.xbe, "rb") as fh:
        xbe = fh.read()
    probes = [("Default.xbe", w) for w in mac.windows(xbe, 256, 48, start=0x1000)]
    lines = []
    for n in sorted(os.listdir(a.generated)):
        if n.startswith("x86_recomp.") and n.endswith(".cpp") and len(lines) < 64:
            with open(os.path.join(a.generated, n), "rb") as fh:
                body = [l.strip() for l in fh.read().split(b"\n")]
            body = [l for l in body if len(l) >= 40 and re.search(rb"(sub_|0x)[0-9A-Fa-f]{6,8}", l)]
            if body:
                lines.append(body[len(body) // 2])
    probes += [("generated C++", l) for l in lines]
    print("looking for %d pieces of the game's code and data (%d byte windows of 48 bytes, %d lines) in %d files" % (len(probes), len(probes) - len(lines), len(lines), len(files)))
    if len(probes) < 256:
        problems.append("only %d probes of the game's code could be made: the xbe or the generated folder given is too small to look for" % len(probes))
    patterns = mac.machine_patterns()
    print("looking for the names of this machine: %s" % ", ".join(label for label, _ in patterns))
    for f in files:
        blob = data[f]
        if not blob:
            continue
        for what, w in probes:
            at = blob.find(w)
            if at >= 0:
                problems.append("%s holds a piece of %s (at byte %d)" % (f, what, at))
                break
        for label, pat in patterns:
            hit = re.search(pat, blob)
            if hit:
                problems.append("%s names the machine or user that built it (%s): %r" % (f, label, bytes(hit.group(0))[:60]))
                break

    # 8. the icon, and the headers of the assets
    icons = re.findall(r"^application-icon-(\d+):'([^']+)'", badging, re.M)
    drawn = load_module("make_android_icon", os.path.join(repo, "tools", "make_android_icon.py")).expected()
    density_of = {"mdpi": 160, "hdpi": 240, "xhdpi": 320, "xxhdpi": 480, "xxxhdpi": 640}
    seen = set()
    for dpi, path in icons:
        m = re.search(r"mipmap-([a-z]+)", path)
        want_png = drawn.get(m.group(1)) if m else None
        if want_png is None or path not in data:
            problems.append("the launcher icon %s (%s dpi) is not one of the five densities' ic_launcher.png" % (path, dpi))
        elif data[path] != want_png:
            problems.append("the launcher icon %s is not the plain H of tools/make_android_icon.py (SHA-256 %s, wanted %s): it may be made from the disc" %
                            (path, sha256(data[path])[:16], sha256(want_png)[:16]))
        else:
            seen.add(m.group(1))
    print("launcher icons equal the plain ones drawn here: %s" % (", ".join(sorted(seen)) or "none"))
    if seen != set(density_of):
        problems.append("the launcher icon is not the plain one at every density (matched: %s)" % (", ".join(sorted(seen)) or "none"))
    for f in files:
        if f.startswith("res/") and f.endswith(".png") and not any(f == p for _, p in icons):
            problems.append("a picture that is not the launcher icon: " + f)
    same = 0
    for rel, src in [("assets/compiler/include/cpu/x86_ops.h", "sdk/runtime/cpu/x86_ops.h"), ("assets/compiler/include/cpu/x86_context.h", "sdk/runtime/cpu/x86_context.h"),
                     ("assets/compiler/xdk/4432/layout.toml", "sdk/xdk/4432/layout.toml")] + [
            ("assets/compiler/include/freestanding/" + n, "sdk/runtime/cpu/freestanding/" + n) for n in ("cmath", "cstdint", "cstring", "limits", "type_traits")]:
        if rel in data:
            with open(os.path.join(repo, src), "rb") as fh:
                if fh.read() == data[rel]:
                    same += 1
                else:
                    problems.append("%s differs from the repository's %s" % (rel, src))
    print("%d of the compiler's data files equal the repository's" % same)

    # 9. the signature
    env = dict(os.environ, JAVA_HOME=java_home)
    rc, out = run([os.path.join(bt, "apksigner"), "verify", "--print-certs", "-v", apk], env=env)
    verified = re.findall(r"Verified using (v[0-9.]+) scheme[^:]*: true", out)
    digests = sorted(set(re.findall(r"certificate SHA-256 digest: ([0-9a-f]{64})", out)))
    dns = sorted(set(re.findall(r"certificate DN: (.*)", out)))
    print("signature: %s; signer %s (%s)" % ("verified with " + ", ".join(verified) if rc == 0 and verified else "NOT verified", ", ".join(d[:16] + "..." for d in digests), "; ".join(dns)))
    if rc != 0 or not verified:
        problems.append("the signature does not verify: " + " / ".join(out.strip().splitlines()[-2:])[:300])
    if len(digests) != 1:
        problems.append("the APK has %d signers, not one" % len(digests))
    debug_dn = any(DEBUG_DN.search(d) for d in dns)
    if a.debug_signed:
        if not debug_dn:
            problems.append("--debug-signed was given, but the signer is not the debug key: %s" % "; ".join(dns))
    else:
        if debug_dn:
            problems.append("the APK is signed with the DEBUG key: it can't be a release")
        if digests and digests != [release_cert]:
            problems.append("the signer's SHA-256 is %s, not the pinned release certificate's %s (tools/android/release-cert.sha256)" % (", ".join(digests), release_cert))

    if problems:
        print("\nAUDIT FAILED:")
        for p in problems:
            print("  - " + p)
        return 1
    print("\nAUDIT PASSED: the app is %s (versionCode %d), only the allowed files, no game code or data, no icon of the game's, none naming the build machine, %s" %
          ("org.xboxsdk.t" + title_id, want_code, "signed with the debug key (a test build)" if a.debug_signed else "signed with the release key"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
