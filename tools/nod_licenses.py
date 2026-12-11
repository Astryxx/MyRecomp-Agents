"""Writes packaging/nod-LICENSES.txt: the license of nod and of every crate and C library that the
release build of libnod links (nod's CMakeLists.txt: the nod-ffi crate with the "-static"
compression features). Run it again when NOD_VERSION in CMakeLists.txt changes.

    git clone --depth 1 --branch <NOD_VERSION> https://github.com/encounter/nod.git nod-src
    python3 -I tools/nod_licenses.py nod-src packaging/nod-LICENSES.txt

With --android it writes the same list for the Android build (tools/build_android.sh: nod-ffi for
aarch64-linux-android, with the same features):

    python3 -I tools/nod_licenses.py --android nod-src packaging/nod-LICENSES-android.txt

Needs cargo. The script reads manifests and Cargo.lock and downloads the crate sources to read their
license files. It builds nothing. CARGO_NET_OFFLINE=true makes it use only the crates that cargo
already has.
"""
import glob
import os
import re
import subprocess
import sys

FEATURES = "compress-bzip2-static,compress-lzma-static,compress-zlib-static,compress-zstd-static,threading"
TARGETS = ["x86_64-pc-windows-msvc", "x86_64-unknown-linux-gnu"]
# license choice for crates that offer more than one, first match wins
PREFER = ["MIT", "Zlib", "0BSD", "BSD-2-Clause", "BSD-3-Clause", "BSL-1.0", "Apache-2.0", "Unicode-3.0"]
# the C libraries that the -sys crates compile into nod: crate, name, license, file in the crate
C_LIBS = {
    "bzip2-sys": ("bzip2 1.0.8", "bzip2 license (BSD style)", "bzip2-1.0.8/LICENSE"),
    "liblzma-sys": ("liblzma (XZ Utils)", "0BSD", "xz/COPYING.0BSD"),
    "libz-sys": ("zlib", "Zlib", "src/zlib/LICENSE"),
    "zstd-sys": ("zstd 1.5.7", "BSD-3-Clause (zstd is also under GPL-2.0; BSD-3-Clause applies here)", "zstd/LICENSE"),
}
ANDROID_TARGETS = ["aarch64-linux-android"]
# for Android targets, the build script of libz-sys links the zlib of the system (libz.so) and
# compiles nothing
ANDROID_SYSTEM_LIBS = {"libz-sys"}
LICENSE_FILE = re.compile(r"^(licen[cs]e|copying|copyright|unlicense)", re.I)


def run(args, cwd):
    return subprocess.run(args, cwd=cwd, check=True, capture_output=True, text=True).stdout


def kind(path):
    name = os.path.basename(path).lower()
    text = open(path, encoding="utf-8", errors="replace").read()
    for key, k in (("mit", "MIT"), ("apache", "Apache-2.0"), ("zlib", "Zlib"), ("bsd-3", "BSD-3-Clause"),
                   ("bsd", "BSD-3-Clause"), ("boost", "BSL-1.0"), ("unicode", "Unicode-3.0")):
        if re.search(r"[-._]" + key, name):
            return k
    if "Boost Software License" in text:   # before MIT: it has the same first sentence
        return "BSL-1.0"
    if "Permission is hereby granted, free of charge" in text:
        return "MIT"
    if "Apache License" in text and "Version 2.0" in text:
        return "Apache-2.0"
    if "provided 'as-is'" in text:
        return "Zlib"
    if "Redistribution and use in source and binary forms" in text:
        return "BSD-3-Clause"
    return None


def choose(expr, files):
    """One license per AND part of the expression, with the file that holds its text."""
    have = {}
    for f in files:
        k = kind(f)
        if k:
            have.setdefault(k, f)
    if "BSD-3-Clause" in have:
        have.setdefault("BSD-2-Clause", have["BSD-3-Clause"])
    out = []
    for part in re.split(r"\s+AND\s+", expr.replace("(", "").replace(")", "")):
        options = [o.strip() for o in re.split(r"\s+OR\s+|/", part)]
        pick = next((p for p in PREFER if p in options and p in have), None)
        if not pick:
            raise SystemExit(f"no license file for '{part}' in {files}")
        out.append((pick, have[pick]))
    return out


def main():
    args = sys.argv[1:]
    android = args[:1] == ["--android"]
    if android:
        args = args[1:]
    nod, dest = os.path.abspath(args[0]), args[1]
    targets = ANDROID_TARGETS if android else TARGETS
    c_libs = {k: v for k, v in C_LIBS.items() if not (android and k in ANDROID_SYSTEM_LIBS)}
    crates = set()
    for t in targets:
        tree = run(["cargo", "tree", "--locked", "-q", "-p", "nod-ffi", "--no-default-features", "--features", FEATURES,
                    "--target", t, "-e", "normal,no-proc-macro", "--prefix", "none", "--format", "{p}|{l}"], nod)
        crates |= {line.replace(" (*)", "") for line in tree.splitlines() if line.strip()}
    for t in targets:
        run(["cargo", "fetch", "--locked", "-q", "--target", t], nod)
    home = os.environ.get("CARGO_HOME", os.path.expanduser("~/.cargo"))
    registry = sorted(glob.glob(os.path.join(home, "registry", "src", "index.crates.io-*")))[0]
    version = run(["git", "describe", "--tags", "--always"], nod).strip()

    if android:
        out = [
            "Licenses of nod and of the libraries in it (Android)",
            "",
            f"The app contains nod {version} (https://github.com/encounter/nod) in libmain.so: the C",
            f"library of its nod-ffi crate, built for {', '.join(targets)} with these features:",
            *("    " + f for f in FEATURES.split(",")),
            "",
            "Most of these crates offer a choice of licenses. Each entry names the license that applies",
            "here and gives its text. The C libraries at the end are compiled into nod. zlib is not one",
            "of them: on Android, the crate libz-sys links the zlib of the system (libz.so).",
            "",
        ]
    else:
        out = [
            "Licenses of nod and of the libraries in it",
            "",
            f"The program contains nod {version} (https://github.com/encounter/nod): the C library of its",
            "nod-ffi crate, with these features:",
            *("    " + f for f in FEATURES.split(",")),
            "",
            "Most of these crates offer a choice of licenses. Each entry names the license that applies",
            "here and gives its text. The C libraries at the end are compiled into nod.",
            "",
        ]

    def entry(title, lic, path):
        text = open(path, encoding="utf-8", errors="replace").read().strip("\n")
        out.extend(["=" * 78, title, f"License: {lic}", "-" * 78, text, ""])

    for line in sorted(crates, key=lambda s: s.lower()):
        spec, expr = line.split("|", 1)
        name, ver = spec.split()[:2]
        if name == "nod-ffi":
            continue   # one entry with nod: the same repository and license files
        d = nod if name == "nod" else os.path.join(registry, f"{name}-{ver.lstrip('v')}")
        files = sorted(os.path.join(d, f) for f in os.listdir(d) if LICENSE_FILE.match(f))
        for lic, path in choose(expr, files):
            title = f"{name} {ver.lstrip('v')}" + (" and nod-ffi (the C library)" if name == "nod" else "")
            entry(title, f"{lic} (offered: {expr})", path)
    for crate, (title, lic, rel) in c_libs.items():
        spec = next(c.split("|", 1)[0] for c in crates if c.startswith(crate + " "))
        name, ver = spec.split()[:2]
        entry(f"{title} (in the crate {crate})", lic, os.path.join(registry, f"{name}-{ver.lstrip('v')}", rel))
    with open(dest, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out))
    print(f"{dest}: {len(crates) - 1} crates, {len(c_libs)} C libraries")


if __name__ == "__main__":
    main()
