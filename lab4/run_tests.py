#!/usr/bin/env python3
"""Check Lab4 IR shape and observable behavior with the framework compiler."""

import argparse
import os
from pathlib import Path
import re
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


def check_case(temp, case, opt=1, *, expected=None):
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
    if expected is None:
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


def check_dead_definitions(temp):
    case = "lab4/tests/dead_definitions.sy"
    before = check_case(temp, case, opt=0)
    after = check_case(temp, case)
    arithmetic = r" = (?:mul|add) i32 "
    counts = len(re.findall(arithmetic, before)), len(re.findall(arithmetic, after))
    assert counts[1] < counts[0]
    assert " = mul i32 " in before and " = mul i32 " not in after
    assert "add i32 5, 0" not in after and "add i32 9, 0" not in after
    assert after.count("call i32 @getint()") == 2
    assert "ptr @value" in after
    assert len(re.findall(r"store i32 ", after)) >= 1
    assert "call void @putint" in after
    print(f"dead_definitions.sy: unused arithmetic {counts[0]} -> {counts[1]}, calls and global store preserved")


def check_local_mem2reg(temp):
    for source in sorted((ROOT / "testcase/optimize/basic_mem2reg").glob("*.sy")):
        ir = check_case(temp, source)
        assert " = alloca " not in ir
        accesses = [line for line in ir.splitlines() if " = load " in line or line.lstrip().startswith("store ")]
        assert all("ptr @" in line for line in accesses)
        print(f"{source.name}: llvm-as and output/exit passed, only global loads/stores remain ({len(accesses)})")
    case = "lab4/tests/local_and_array.sy"
    check_case(temp, case, opt=0)
    ir = check_case(temp, case)
    assert not re.search(r" = alloca (?:i32|float)\b", ir)
    assert " = alloca [2 x i32]" in ir and "call void @putarray" in ir
    print("local_and_array.sy: scalar slots promoted, array and pointer argument preserved")


def check_dominance(temp):
    cpp_check(temp, "lab4/tests/dominance.cpp", ["utils/dom_analyser.cpp"])


def check_full_mem2reg(temp):
    cases = ("testcase/optimize/mem2reg/complex_phi.sy", "lab4/tests/branches_and_loops.sy")
    for case in cases:
        check_case(temp, case, opt=0)
        ir = check_case(temp, case)
        assert " = alloca " not in ir and " = load " not in ir and "\tstore " not in ir
        count = ir.count(" = phi ")
        assert count > 0 and " = phi i32 " in ir
        if case.endswith("branches_and_loops.sy"):
            assert " = phi float " in ir
        print(f"{Path(case).name}: llvm-as and output/exit passed, {count} phis, no stack slots or loads/stores")


def check_scalar_cse(temp):
    course = "testcase/optimize/scalar_cse/cse1.sy"
    before = check_case(temp, course, opt=0).count(" = add i32 ")
    after = check_case(temp, course).count(" = add i32 ")
    assert 0 < after < before // 2, (before, after)
    print(f"cse1.sy: llvm-as and output/exit passed, additions {before} -> {after}")

    case = "lab4/tests/scalar_cse.sy"
    check_case(temp, case, opt=0)
    ir = check_case(temp, case)
    for function, count in (("dominated", 1), ("siblings", 2)):
        body = re.search(rf"define i32 @{function}\(.*?\n\}}", ir, re.S).group()
        assert body.count(" = mul i32 ") == count
    print("scalar_cse.sy: reused dominated expressions, preserved independent sibling expressions")


def check_empty_global(temp):
    case = "testcase/functional/Advanced/74_json.sy"
    for opt in (0, 1):
        ir = check_case(temp, case, opt=opt)
        assert "@buffer = global [50000000 x i32] zeroinitializer" in ir
        print(f"74_json.sy -O{opt}: 50,000,000-element global emitted as zeroinitializer; output/exit passed")


def check_tensor(temp):
    cases = {
        "tensor_basic.sy": "21 24 27 30\n5 12 21 32\n1 2 0 1\n6 8 10 12\n36\n58 64 139 154\n0\n",
        "tensor_ops.sy": "4 4 4 4\n0x1p-1 0x1.2p+2 0x1p-1\n19 22 43 50\n0\n",
        "tensor_param.sy": "21\n0\n",
    }
    for name, expected in cases.items():
        for opt in (0, 1):
            check_case(temp, f"lab3/{name}", opt=opt, expected=expected)
        print(f"{name}: llvm-as and output/exit passed at -O0 and -O1")
    result = run([
        ROOT / "bin/compiler", "-ast", "-o", temp / "rejected.ast", "lab3/tensor_error.sy"
    ], expect=1)
    assert "Semantic check failed" in result.stderr and "tensor" in result.stderr
    print("tensor_error.sy: semantic rejection preserved")


CHECKS = {
    "unreachable": check_unreachable,
    "dce": check_dead_definitions,
    "local": check_local_mem2reg,
    "dom": check_dominance,
    "mem2reg": check_full_mem2reg,
    "cse": check_scalar_cse,
    "global-init": check_empty_global,
    "tensor": check_tensor,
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
