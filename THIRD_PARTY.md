# Third-party components

| Component | Use | License |
|---|---|---|
| [libcapt](https://github.com/darkvision77/libcapt) by Andrey Antufyev | CAPT v1 protocol and SCoA compression, linked into `lbp1120.exe` | BSD 2-Clause |
| [Ghostscript 10.08.1](https://www.ghostscript.com/) by Artifex Software | Separate, unmodified program that converts PostScript to 1-bit images | [AGPL v3](https://www.gnu.org/licenses/agpl-3.0.html), see `gs/COPYING` |
| Microsoft Visual C++ Redistributable | Unmodified Microsoft installer, needed by Ghostscript, run only if missing | Microsoft license terms |
| libc++ and mingw-w64 runtime, from [Zig](https://ziglang.org/) | Statically linked into `lbp1120.exe` | Apache 2.0 with LLVM exception; mingw-w64 runtime licenses |

Ghostscript is not stored in this repository. It is included in the release zip,
and its complete source code (`ghostscript-10.08.1.tar.xz`) is attached to the same release.

Canon and LASER SHOT are trademarks of Canon Inc. This project is not affiliated with or endorsed by Canon.
