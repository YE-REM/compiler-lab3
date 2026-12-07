#!/usr/bin/env python3
"""Check Lab4 IR shape and observable behavior with the framework compiler."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def run(args, *, stdin="", expect=0):
    proc = subprocess.run(
        args, cwd=ROOT, input=stdin, text=True, capture_output=True, timeout=30
    )
    if expect is not None and proc.returncode != expect:
        raise AssertionError(
            f"{shlex.join(str(a) for a in args)}: exit {proc.returncode}\n"
            f"{proc.stdout}{proc.stderr}"
        )
    return proc


def check_case(temp, case, opt=1):
    source = ROOT / case
    ir = temp / f"{source.stem}-O{opt}.ll"
    executable = temp / f"{source.stem}-O{opt}.bin"
    run([ROOT / "bin/compiler", "-llvm", f"-O{opt}", "-o", ir, source])
    run(["llvm-as-15", ir, "-o", os.devnull])
    run(["clang-15", "-O0", "-Wno-override-module", ir, ROOT / "lib/libsysy_x86.a", "-o", executable])
    inp = source.with_suffix(".in")
    result = run([executable], stdin=inp.read_text() if inp.exists() else "", expect=None)
    observed = result.stdout
    if observed and not observed.endswith("\n"):
        observed += "\n"
    observed += f"{result.returncode}\n"
    expected = source.with_suffix(".out").read_text()
    if observed.splitlines() != expected.splitlines():
        raise AssertionError(f"{case} -O{opt}: expected {expected!r}, observed {observed!r}\n{result.stderr}")
    return ir.read_text()


def cpp_check(temp, source, sources):
    exe = temp / Path(source).stem
    run([
        *shlex.split(os.environ.get("CXX", "g++")),
        "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
        "-I.", "-Iinterfaces", "-Iutils", source, *sources, "-o", exe,
    ])
    print(run([exe]).stdout, end="")


def check_unreachable(temp):
    objects = sorted(o for o in (ROOT / "obj").rglob("*.o") if o.name != "main.o")
    cpp_check(temp, "lab4/tests/cfg.cpp", objects)
    for source in sorted((ROOT / "testcase/optimize/eliUnreachablebb").glob("*.sy")):
        ir = check_case(temp, source)
        size = len(ir.encode())
        assert size <= 8000, (source.name, size)
        print(f"{source.name}: llvm-as, output/exit and IR size passed ({size} bytes)")


CHECKS = {
    "unreachable": check_unreachable,
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("steps", nargs="*", help=" ".join(CHECKS))
    names = parser.parse_args().steps or list(CHECKS)
    for name in names:
        if name not in CHECKS:
            parser.error(f"unknown check: {name}")
    with tempfile.TemporaryDirectory(prefix="compiler-lab4-test-") as directory:
        for name in names:
            CHECKS[name](Path(directory))


if __name__ == "__main__":
    main()
