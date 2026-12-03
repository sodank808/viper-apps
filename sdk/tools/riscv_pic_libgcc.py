#!/usr/bin/env python3
"""Copies a RISC-V libgcc.a without the members a shared object can't hold.

An ELF app is linked as a shared object (-fPIC -shared), and some of libgcc's
members address their tables and constants absolutely (R_RISCV_HI20, LO12_I,
LO12_S): the linker refuses them ("can not be used when making a shared
object"). This writes a copy of the archive without those members, so the
app's calls to their functions stay undefined and the loader binds them to the
firmware's copies, which exports/libgcc.txt lists. It fails if a removed
member defines a function that list doesn't name (other than ones apps can't
use), so a toolchain update can't quietly leave an app with a call nothing
resolves.

    riscv_pic_libgcc.py --objdump OBJDUMP --ar AR --nm NM --exports exports/libgcc.txt \\
        LIBGCC OUTPUT
"""

import argparse
import pathlib
import re
import shutil
import subprocess
import sys

ABSOLUTE = re.compile(r"\bR_RISCV_(HI20|LO12_I|LO12_S)\b")
# Functions apps can't use: unwinding (no exceptions), emulated TLS, the
# frame registry, and 128-bit long double
UNUSABLE = re.compile(r"^(_Unwind_|__emutls_|__register_frame|__deregister_frame|"
                      r"__frame_state_for|__gcc_personality_v0)|tf\d$|tc\d$")


def members_with_absolute_relocations(objdump, archive):
    out = subprocess.run([objdump, "-r", archive], check=True, capture_output=True,
                         text=True).stdout
    members, current = set(), None
    for line in out.splitlines():
        m = re.match(r"^(\S+):\s+file format", line)
        if m:
            current = m.group(1)
        elif current and ABSOLUTE.search(line):
            members.add(current)
    return members


def defined_functions(nm, archive, members):
    out = subprocess.run([nm, "-g", "--defined-only", archive], check=True,
                         capture_output=True, text=True).stdout
    functions, current = set(), None
    for line in out.splitlines():
        m = re.match(r"^(\S+):$", line)
        if m:
            current = m.group(1)
            continue
        parts = line.split()
        if current in members and len(parts) == 3 and parts[1] == "T":
            functions.add(parts[2])
    return functions


def exported_names(path):
    names = set()
    for line in pathlib.Path(path).read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            names.add(line.split()[0])
    return names


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--objdump", required=True)
    parser.add_argument("--ar", required=True)
    parser.add_argument("--nm", required=True)
    parser.add_argument("--exports", required=True, help="exports/libgcc.txt")
    parser.add_argument("libgcc", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    args = parser.parse_args(argv)

    members = members_with_absolute_relocations(args.objdump, args.libgcc)
    functions = defined_functions(args.nm, args.libgcc, members)
    missing = sorted(f for f in functions - exported_names(args.exports)
                     if not UNUSABLE.search(f))
    if missing:
        print(f"{args.libgcc}: these libgcc functions can't be linked into an app and "
              f"the firmware doesn't export them; add them to {args.exports}: "
              f"{' '.join(missing)}", file=sys.stderr)
        return 1

    args.output.parent.mkdir(parents=True, exist_ok=True)
    tmp = args.output.with_suffix(".tmp")
    shutil.copyfile(args.libgcc, tmp)
    if members:
        subprocess.run([args.ar, "d", str(tmp), *sorted(members)], check=True)
    tmp.replace(args.output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
