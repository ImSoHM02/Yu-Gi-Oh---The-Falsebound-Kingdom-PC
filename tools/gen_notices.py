#!/usr/bin/env python3
"""Write dist/THIRD_PARTY_NOTICES.txt from the licence texts of what the release links and ships.

  gen_notices.py --deps <build dir>/_deps [--cache <dir>] [--out dist/THIRD_PARTY_NOTICES.txt]

The texts come from the build's fetched sources (_deps, the versions pinned by Aurora and cmake/AuroraPin.cmake) and, for
the prebuilt packages that ship without them (Dawn, nod, the DirectX Shader Compiler, libusb inside SDL3.dll, the Rust crates
inside nod.dll), from the upstream repositories at the pinned commits. Downloads are kept in --cache. The output is committed
(dist/) so it can be reviewed; tools/package.py checks that every shipped DLL and linked library has an entry.

Bump this together with the Aurora pin: every version below must match cmake/AuroraPin.cmake and Aurora's own
dependency versions (docs/link-bringup.md, "Aurora pin").
"""
import argparse
import io
import tarfile
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
PORT = HERE.parent

AURORA = "77997d4591df5196bd81e5cc758a430864111988"
DAWN = "1155e0ed531126f33a1279afa029349651ca1c93"
DXC = "13730886e6a9019e4e0823746470f3ab75341d6b"
GH = "https://raw.githubusercontent.com"

# Rust crates compiled into nod.dll (nod-ffi 2.0.0-alpha.12 with compress-*-static and threading, from its Cargo.lock; build
# scripts and proc-macro crates are left out: they run at build time and put no code in the library).
CRATES_APACHE = [  # dual or multi licensed, used under Apache-2.0
    ("adler2", "2.0.1", "0BSD OR MIT OR Apache-2.0"), ("aes", "0.9.2", "MIT OR Apache-2.0"),
    ("allocator-api2", "0.2.21", "MIT OR Apache-2.0"), ("base16ct", "1.0.0", "Apache-2.0 OR MIT"),
    ("block-buffer", "0.12.0", "MIT OR Apache-2.0"), ("block-padding", "0.4.2", "MIT OR Apache-2.0"),
    ("bzip2-sys", "0.1.13+1.0.8", "MIT/Apache-2.0"), ("cbc", "0.2.1", "MIT OR Apache-2.0"),
    ("cfg-if", "1.0.4", "MIT OR Apache-2.0"), ("cipher", "0.5.2", "MIT OR Apache-2.0"),
    ("cpubits", "0.1.1", "MIT OR Apache-2.0"), ("cpufeatures", "0.3.0", "MIT OR Apache-2.0"),
    ("crc32fast", "1.5.0", "MIT OR Apache-2.0"), ("crossbeam-channel", "0.5.15", "MIT OR Apache-2.0"),
    ("crossbeam-utils", "0.8.21", "MIT OR Apache-2.0"), ("crypto-common", "0.2.2", "MIT OR Apache-2.0"),
    ("digest", "0.11.3", "MIT OR Apache-2.0"), ("dyn-clone", "1.0.20", "MIT OR Apache-2.0"),
    ("either", "1.16.0", "MIT OR Apache-2.0"), ("encoding_rs", "0.8.35", "(Apache-2.0 OR MIT) AND BSD-3-Clause"),
    ("equivalent", "1.0.2", "Apache-2.0 OR MIT"), ("hashbrown", "0.17.1", "MIT OR Apache-2.0"),
    ("higher-kinded-types", "0.2.1", "Zlib OR MIT OR Apache-2.0"), ("hybrid-array", "0.4.12", "MIT OR Apache-2.0"),
    ("inout", "0.2.2", "MIT OR Apache-2.0"), ("itertools", "0.14.0", "MIT OR Apache-2.0"),
    ("liblzma-sys", "0.4.6", "MIT OR Apache-2.0"), ("libz-sys", "1.1.28", "MIT OR Apache-2.0"),
    ("macro_rules_attribute", "0.2.2", "Apache-2.0 OR MIT OR Zlib"), ("md-5", "0.11.0", "MIT OR Apache-2.0"),
    ("never-say-never", "6.6.666", "Zlib OR MIT OR Apache-2.0"), ("num-traits", "0.2.19", "MIT OR Apache-2.0"),
    ("once_cell", "1.21.4", "MIT OR Apache-2.0"), ("pin-project-lite", "0.2.17", "Apache-2.0 OR MIT"),
    ("polonius-the-crab", "0.5.0", "Zlib OR MIT OR Apache-2.0"), ("sha1", "0.11.0", "MIT OR Apache-2.0"),
    ("thiserror", "2.0.18", "MIT OR Apache-2.0"), ("typenum", "1.20.0", "MIT OR Apache-2.0"),
    ("zerocopy", "0.8.48", "BSD-2-Clause OR Apache-2.0 OR MIT"), ("zstd-sys", "2.0.16+zstd.1.5.7", "MIT/Apache-2.0"),
]
CRATES_OWN_TEXT = [  # (name, version, licence, file inside the .crate or a URL)
    ("bytes", "1.11.1", "MIT", "LICENSE"),
    ("lru", "0.18.4", "MIT", "LICENSE"),
    ("simple_moving_average", "1.0.2", "MIT", "LICENSE"),
    ("tracing", "0.1.44", "MIT", "LICENSE"),
    ("tracing-core", "0.1.36", "MIT", "LICENSE"),
    ("valuable", "0.1.1", "MIT", f"{GH}/tokio-rs/valuable/v0.1.1/LICENSE"),   # the .crate has no licence file
    ("foldhash", "0.2.0", "Zlib", "LICENSE"),
    ("xxhash-rust", "0.8.15", "BSL-1.0", "LICENSE"),
]


class Src:
    def __init__(self, deps: Path, cache: Path):
        self.deps, self.cache = deps, cache
        cache.mkdir(parents=True, exist_ok=True)

    def _get(self, url: str, name: str) -> bytes:
        path = self.cache / name
        if not path.exists():
            req = urllib.request.Request(url, headers={"User-Agent": "fbk-gen-notices"})
            path.write_bytes(urllib.request.urlopen(req).read())
        return path.read_bytes()

    def dep(self, rel: str) -> str:
        return (self.deps / rel).read_text(encoding="utf-8", errors="replace")

    def url(self, url: str) -> str:
        name = url.split("://", 1)[1].replace("/", "_")
        return self._get(url, name).decode("utf-8", errors="replace")

    def crate(self, name: str, ver: str, member: str) -> str:
        if member.startswith("http"):
            return self.url(member)
        data = self._get(f"https://static.crates.io/crates/{name}/{name}-{ver}.crate", f"{name}-{ver}.crate")
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tf:
            return tf.extractfile(f"{name}-{ver}/{member}").read().decode("utf-8", errors="replace")


def lines_between(text: str, start: str, end: str | None) -> str:
    """The part of text from the line containing start up to (not including) the line containing end."""
    out, on = [], False
    for line in text.splitlines():
        if not on and start in line:
            on = True
        elif on and end and end in line:
            break
        if on:
            out.append(line)
    return "\n".join(out)


def strip_comment(text: str) -> str:
    return "\n".join(line.lstrip("/").lstrip("* ").rstrip() if line.strip().startswith(("//", "*", "/*")) else line
                     for line in text.splitlines())


def build(s: Src) -> str:
    rule = "=" * 100
    sub = "-" * 100
    parts: list[str] = []
    contents: list[str] = []

    def entry(eid: str, title: str, where: str, version: str, licence: str, *texts: str):
        contents.append(f"  [{eid}] {title}  ({where})")
        body = [rule, f"[{eid}] {title}", f"In: {where}", f"Version: {version}", f"Licence: {licence}", sub]
        for t in texts:
            body += [t.strip("\n"), ""]
        parts.append("\n".join(body))

    apache = "Apache License 2.0 (full text in [appendix-apache-2.0] at the end of this file)"

    # ---- in yugioh_fk.exe -------------------------------------------------------------------------------------------
    sram = s.dep("aurora-src/lib/card/SRAM.hpp")
    magic = s.dep("aurora-src/include/magic_enum.hpp")
    entry("aurora", "Aurora (GameCube SDK reimplementation)", "yugioh_fk.exe", f"commit {AURORA}", "MIT",
          s.dep("aurora-src/LICENSE"),
          "Aurora's memory-card code is based on kabufuda (AxioDL). Aurora includes code from libogc "
          "(lib/card/SRAM.hpp), under this licence:",
          lines_between(sram, "system.h -- OS functions", "-----------------------------------------------------------*/"),
          "Aurora includes magic_enum 0.7.2 (include/magic_enum.hpp):",
          strip_comment(lines_between(magic, "Licensed under the MIT License", "#ifndef")))
    entry("imgui", "Dear ImGui", "yugioh_fk.exe", "1.91.9b (docking branch)", "MIT",
          s.dep("imgui-src/LICENSE.txt"),
          "Dear ImGui includes stb_rect_pack, stb_textedit and stb_truetype by Sean Barrett (used under their MIT licence, "
          "Copyright (c) 2017 Sean Barrett, same terms as above) and the ProggyClean font by Tristan Grimmer "
          "(Copyright (c) 2004, 2005 Tristan Grimmer, MIT licence, same terms as above).")
    entry("freetype", "FreeType", "yugioh_fk.exe", "2.14.3", "The FreeType License (FTL), chosen from FTL or GPLv2",
          "Portions of this software are copyright (c) 2026 The FreeType Project (https://freetype.org). All rights reserved.",
          s.dep("freetype-src/docs/FTL.TXT"),
          "The BDF and PCF drivers of FreeType come with these licences (src/bdf/README, src/pcf/README):",
          lines_between(s.dep("freetype-src/src/bdf/README"), "Copyright (C) 2001-2002 by Francesco Zappa Nardelli", "Credits"),
          lines_between(s.dep("freetype-src/src/pcf/README"), "Copyright (C) 2000 by Francesco Zappa Nardelli", "Credits"))
    entry("fmt", "{fmt}", "yugioh_fk.exe", "12.1.0", "MIT (with the optional binary exception)", s.dep("fmt-src/LICENSE"))
    entry("abseil", "Abseil C++ (abseil-cpp)", "yugioh_fk.exe", "20240722.0", apache,
          "Copyright The Abseil Authors. Licensed under the Apache License, Version 2.0.")
    entry("xxhash", "xxHash", "yugioh_fk.exe", "0.8.3", "BSD 2-Clause", s.dep("xxhash-src/LICENSE"))
    entry("zstd", "Zstandard (zstd)", "yugioh_fk.exe, nod.dll", "1.5.7", "BSD 3-Clause (chosen from BSD or GPLv2)",
          s.dep("zstd-src/LICENSE"))
    entry("sqlite", "SQLite", "yugioh_fk.exe", "3.51.3", "Public domain",
          "The author disclaims copyright to this source code. In place of a legal notice, here is a blessing:\n"
          "    May you do good and not evil.\n    May you find forgiveness for yourself and forgive others.\n"
          "    May you share freely, never taking more than you give.")
    entry("tracy", "Tracy Profiler (client)", "yugioh_fk.exe (linked, profiling off)", "0.14.1", "BSD 3-Clause",
          "The library is on the program's link line but is built with profiling switched off (TRACY_ENABLE=OFF), so no "
          "Tracy code ends up in the program. Listed for completeness.",
          s.dep("tracy-src/LICENSE"))
    # the network layer of online versus and its router port mapping (cmake/NetLibs.cmake: the versions there)
    entry("enet", "ENet (reliable UDP networking)", "yugioh_fk.exe", "1.3.18", "MIT", s.dep("enet-src/LICENSE"))
    entry("monocypher", "Monocypher (cryptography library)", "yugioh_fk.exe", "4.0.2",
          "BSD 2-Clause (chosen from BSD 2-Clause or CC0-1.0)", s.dep("monocypher-src/LICENCE.md"))
    entry("miniupnpc", "miniupnpc (UPnP port mapping client)", "yugioh_fk.exe", "2.3.3", "BSD 3-Clause",
          s.dep("miniupnpc-src/miniupnpc/LICENSE"))
    # the settings menu's typeface and icons, compiled into the program from third_party/fonts (cmake/embed_files.cmake)
    fonts = PORT / "third_party" / "fonts"
    entry("atkinson-hyperlegible-next", "Atkinson Hyperlegible Next (the settings menu's typeface)", "yugioh_fk.exe",
          "2.001 (googlefonts/atkinson-hyperlegible-next, commit 7925f50f649b3813257faf2f4c0b381011f434f1; Regular and SemiBold)",
          "SIL Open Font License 1.1", (fonts / "OFL-AtkinsonHyperlegibleNext.txt").read_text(encoding="utf-8"))
    entry("lucide", "Lucide icons (the settings menu's icons, a subset of the icon font)", "yugioh_fk.exe", "lucide-static 1.67.0",
          "ISC", (fonts / "LICENSE-Lucide.txt").read_text(encoding="utf-8"))

    # ---- DLLs next to the exe ---------------------------------------------------------------------------------------
    entry("libpng", "libpng", "libpng16.dll (Windows), yugioh_fk (Linux)", "1.6.58", "PNG Reference Library License version 2", s.dep("png-src/LICENSE"))
    entry("zlib-ng", "zlib-ng (zlib-compatible build)", "zlib1.dll (Windows), lib/libz.so.1 (Linux)", "2.3.3", "zlib License", s.dep("zlib-src/LICENSE.md"))
    entry("sdl3", "SDL (Simple DirectMedia Layer)", "SDL3.dll (Windows), yugioh_fk (Linux)", "3.4.10 (Windows: encounter/sdl3-build release v3.4.10, built with libusb; Linux: built from the SDL "
          "release-3.4.10 source, without libusb)",
          "zlib License", s.dep("sdl3_prebuilt-src/licenses/SDL3/LICENSE.txt"),
          "SDL includes HIDAPI, used under its BSD-style licence:",
          s.url(f"{GH}/libsdl-org/SDL/release-3.4.10/src/hidapi/LICENSE-bsd.txt"),
          "SDL3.dll in this release has libusb 1.0.29 linked into it (for USB controller adapters). libusb is licensed under "
          "the GNU Lesser General Public License, version 2.1 or later (full text in [appendix-lgpl-2.1]). Its source code is "
          "available from https://github.com/libusb/libusb/releases/tag/v1.0.29 , the SDL source from "
          "https://github.com/libsdl-org/SDL/releases/tag/release-3.4.10 , and the build that combines them from "
          "https://github.com/encounter/sdl3-build . You may replace SDL3.dll with your own build of SDL 3.4 (with a modified "
          "libusb or without it); the program loads it by name from its own folder.",
          s.url(f"{GH}/libusb/libusb/v1.0.29/AUTHORS"))
    dawn_tp = [
        ("Abseil C++ (Chromium copy)", "Apache-2.0", "Copyright The Abseil Authors. " + apache + "."),
        ("SPIRV-Tools 5b5a2523", "Apache-2.0", "Copyright The Khronos Group Inc. and the SPIRV-Tools authors. " + apache + "."),
        ("SPIRV-Headers 942fe4b9", "MIT (Khronos)",
         s.url(f"{GH}/KhronosGroup/SPIRV-Headers/942fe4b988359a0750b79f0ae7ed735994d3147d/LICENSE")),
        ("Vulkan-Headers f9973cd9", "Apache-2.0 OR MIT, used under Apache-2.0", "Copyright 2015-2026 The Khronos Group Inc. " + apache + "."),
        ("Vulkan-Utility-Libraries 6673ca41", "Apache-2.0",
         "Copyright 2023 The Khronos Group Inc., Copyright 2023 Valve Corporation, Copyright 2023 LunarG, Inc. " + apache + "."),
        ("webgpu-headers 01addc4b", "BSD 3-Clause",
         s.url(f"{GH}/webgpu-native/webgpu-headers/01addc4ba8a2915a061b7095a6768b512071ab96/LICENSE")),
        ("RenderDoc in-application API header (renderdoc_app.h, 1.40)", "MIT", s.url(f"{GH}/baldurk/renderdoc/v1.40/LICENSE.md")),
    ]
    dawn_texts = [s.url(f"{GH}/encounter/dawn/{DAWN}/LICENSE"),
                  "Dawn also contains these third-party components (from Dawn's DEPS at that commit):"]
    for name, lic, text in dawn_tp:
        dawn_texts += [f"--- {name} ({lic})", text]
    entry("dawn", "Dawn and Tint (WebGPU implementation)", "webgpu_dawn.dll (Windows), yugioh_fk (Linux)",
          f"commit {DAWN} (encounter/dawn release v20260807.225922)", "BSD 3-Clause (with the other notices in its LICENSE)",
          *dawn_texts)
    entry("dxcompiler", "DirectX Shader Compiler (open-source build)", "dxcompiler.dll (Windows only)",
          f"1.9.0.1, commit {DXC}, built from source by the Dawn release", "University of Illinois/NCSA Open Source License "
          "(LLVM), with the third-party notices below",
          s.url(f"{GH}/microsoft/DirectXShaderCompiler/{DXC}/LICENSE.TXT"),
          s.url(f"{GH}/microsoft/DirectXShaderCompiler/{DXC}/ThirdPartyNotices.txt"))
    entry("dxil", "DXIL validator (Microsoft)", "dxil.dll (Windows only)",
          "1.8.2502.11, from the Windows SDK 10.0.26100 (copied by the Dawn release build)",
          "Microsoft Software License Terms for the Windows SDK: Distributable Code (REDIST list: Redist\\D3D\\x64\\dxil.dll)",
          "dxil.dll is Microsoft Distributable Code, (c) Microsoft Corporation. All rights reserved. It is included unmodified "
          "and only as part of this program. By using this program you agree to these terms for dxil.dll: you may use it only "
          "with this program and only on Microsoft Windows; you may not separate it from this program to distribute it on its "
          "own; you may not reverse engineer, decompile or disassemble it except where the law permits it in spite of this "
          "limitation; you may not remove or alter its copyright, trademark or patent notices; it is provided \"as is\" "
          "without warranty of any kind, and Microsoft and its suppliers are not liable for any damages arising from its use. "
          "Microsoft's trademarks are used only to identify the file; this program is not made or endorsed by Microsoft.")
    nod_texts = [s.url(f"{GH}/encounter/nod/v2.0.0-alpha.12/LICENSE-MIT"),
                 "nod.dll is written in Rust and contains the Rust standard library (MIT OR Apache-2.0, used under Apache-2.0; "
                 "its compiler_builtins part also Apache-2.0 WITH LLVM-exception) and these crates, used under Apache-2.0 "
                 "(see [appendix-apache-2.0]) where they offer it:"]
    nod_texts.append("\n".join(f"  {n} {v}  ({lic})" for n, v, lic in CRATES_APACHE))
    nod_texts.append("encoding_rs includes data from the WHATWG Encoding Standard under this licence:")
    nod_texts.append(s.crate("encoding_rs", "0.8.35", "LICENSE-WHATWG"))
    nod_texts.append("crossbeam-channel carries these third-party notices:")
    nod_texts.append(s.crate("crossbeam-channel", "0.5.15", "LICENSE-THIRD-PARTY"))
    for n, v, lic, member in CRATES_OWN_TEXT:
        nod_texts += [f"--- {n} {v} ({lic})", s.crate(n, v, member)]
    nod_texts += ["The bzip2-sys, liblzma-sys, libz-sys and zstd-sys crates build these C libraries into nod.dll:",
                  "--- bzip2 / libbzip2 1.0.8 (bzip2 licence)", s.crate("bzip2-sys", "0.1.13+1.0.8", "bzip2-1.0.8/LICENSE"),
                  "--- XZ Utils liblzma (0BSD)", s.crate("liblzma-sys", "0.4.6", "xz/COPYING.0BSD"),
                  "--- zlib 1.3.2 (zlib License)", s.crate("libz-sys", "1.1.28", "src/zlib/LICENSE"),
                  "--- Zstandard 1.5.7: see [zstd] above."]
    entry("nod", "nod (GameCube and Wii disc image reader)", "nod.dll (Windows), yugioh_fk (Linux)", "2.0.0-alpha.12 (encounter/nod release)",
          "MIT OR Apache-2.0, used under MIT", *nod_texts)

    # ---- appendices -------------------------------------------------------------------------------------------------
    entry("appendix-apache-2.0", "Apache License, Version 2.0", "referenced above", "2.0", "Apache-2.0",
          s.url(f"{GH}/encounter/nod/v2.0.0-alpha.12/LICENSE-APACHE"))
    entry("appendix-lgpl-2.1", "GNU Lesser General Public License, version 2.1 (libusb)", "referenced above", "2.1", "LGPL-2.1",
          s.url(f"{GH}/libusb/libusb/v1.0.29/COPYING"))

    head = ["THIRD-PARTY SOFTWARE NOTICES", "",
            "This program uses the third-party software listed below. Each entry names the file it is in, its version and its",
            "licence, followed by the copyright notices and licence texts that its licence asks to be passed on.", "",
            "On Linux the program is yugioh_fk: where an entry says yugioh_fk.exe, read yugioh_fk. The Linux release has",
            "libpng, SDL, Dawn and nod linked into yugioh_fk and zlib-ng in lib/libz.so.1; it has no dxcompiler.dll or dxil.dll.", "",
            "Contents:", *contents, ""]
    return "\n".join(head + parts) + "\n" + rule + "\n"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--deps", required=True, type=Path, help="<build dir>/_deps of a build configured with the pin")
    ap.add_argument("--cache", type=Path, default=None, help="download cache (default: <deps>/../notices_cache)")
    ap.add_argument("--out", type=Path, default=PORT / "dist" / "THIRD_PARTY_NOTICES.txt")
    args = ap.parse_args()
    text = build(Src(args.deps, args.cache or args.deps.parent / "notices_cache"))
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(text.replace("\r\n", "\n"), encoding="utf-8", newline="\n")   # package.py writes the release copy with CRLF
    print(f"wrote {args.out} ({len(text):,} characters)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
