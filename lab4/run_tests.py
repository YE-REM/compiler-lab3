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
    # 编译和链接通常要求退出码为 0。运行样例时传 expect=None，让调用方将实际退出码与答案一起核对。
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
    # 文件名带优化级别，同一个样例的两份 IR 可以分别统计，不会在第二次编译时覆盖第一份。
    ir = temp / f"{source.stem}-O{opt}.ll"
    executable = temp / f"{source.stem}-O{opt}.bin"
    run([ROOT / "bin/compiler", "-llvm", f"-O{opt}", "-o", ir, source])
    # 先验证 IR 结构，例如 Phi 的来源是否与前驱一致。组装成功仍可能算错，接下来还要链接并运行。
    run(["llvm-as-15", ir, "-o", os.devnull])
    # 只切换课程编译器的优化级别，Clang 固定用 -O0。后续指令统计也直接读取课程编译器生成的 .ll。
    run(["clang-15", "-O0", "-Wno-override-module", ir, ROOT / "lib/libsysy_x86.a", "-o", executable])
    inp = source.with_suffix(".in")
    result = run([executable], stdin=inp.read_text() if inp.exists() else "", expect=None)
    # 课程 .out 的最后一行是退出码。putint 不自动换行，需先补齐行尾，避免将输出 7 和退出码 0 拼成 70。
    # 只取标准输出，运行库在标准错误中打印的计时信息不属于答案。
    observed = result.stdout
    if observed and not observed.endswith("\n"):
        observed += "\n"
    observed += f"{result.returncode}\n"
    # 默认读取同名 .out。张量回归直接传入多行答案，沿用相同的输出和退出码比较规则。
    if expected is None:
        expected = source.with_suffix(".out").read_text()
    if observed.splitlines() != expected.splitlines():
        raise AssertionError(f"{case} -O{opt}: expected {expected!r}, observed {observed!r}\n{result.stderr}")
    return ir.read_text()


def cpp_check(temp, source, sources):
    # 将构造测试图的 C++ 入口与被测实现链接，直接检查内部数据结构，避免把前端生成 IR 的差异混进来。
    exe = temp / Path(source).stem
    run([
        *shlex.split(os.environ.get("CXX", "g++")),
        "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
        "-I.", "-Iinterfaces", "-Iutils", source, *sources, "-o", exe,
    ])
    print(run([exe]).stdout, end="")


def check_unreachable(temp):
    # cfg.cpp 自带 main，只复用编译器的其余目标文件，防止链接时产生两个入口。
    objects = sorted(o for o in (ROOT / "obj").rglob("*.o") if o.name != "main.o")
    cpp_check(temp, "lab4/tests/cfg.cpp", objects)
    for source in sorted((ROOT / "testcase/optimize/eliUnreachablebb").glob("*.sy")):
        ir = check_case(temp, source)
        # 不可达代码即使没删也不会改变输出。按整份 IR 的字节数检查上限，配合上面的图结构断言。
        size = len(ir.encode())
        assert size <= 8000, (source.name, size)
        print(f"{source.name}: llvm-as, output/exit and IR size passed ({size} bytes)")


def check_dead_definitions(temp):
    case = "lab4/tests/dead_definitions.sy"
    before = check_case(temp, case, opt=0)
    after = check_case(temp, case)
    # 生成整数字面量也会用到 add。只数 i32 的乘法和加法，再检查死表达式里的乘法、常数 5 和 9。
    arithmetic = r" = (?:mul|add) i32 "
    counts = len(re.findall(arithmetic, before)), len(re.findall(arithmetic, after))
    assert counts[1] < counts[0]
    assert " = mul i32 " in before and " = mul i32 " not in after
    assert "add i32 5, 0" not in after and "add i32 9, 0" not in after
    # 第二次 getint 的返回值未使用，但它会消费输入。还要核对全局地址、写内存和输出调用是否保留。
    assert after.count("call i32 @getint()") == 2
    assert "ptr @value" in after
    assert len(re.findall(r"store i32 ", after)) >= 1
    assert "call void @putint" in after
    print(f"dead_definitions.sy: unused arithmetic {counts[0]} -> {counts[1]}, calls and global store preserved")


def check_local_mem2reg(temp):
    # 这组样例里的局部槽应全部消失。全局变量仍由 @ 名称寻址，所以允许直接读写全局地址。
    for source in sorted((ROOT / "testcase/optimize/basic_mem2reg").glob("*.sy")):
        ir = check_case(temp, source)
        assert " = alloca " not in ir
        accesses = [line for line in ir.splitlines() if " = load " in line or line.lstrip().startswith("store ")]
        assert all("ptr @" in line for line in accesses)
        print(f"{source.name}: llvm-as and output/exit passed, only global loads/stores remain ({len(accesses)})")
    case = "lab4/tests/local_and_array.sy"
    check_case(temp, case, opt=0)
    ir = check_case(temp, case)
    # 同一函数中混放局部标量和数组，要求 x、y 提升成功，同时保留传给 putarray 的数组存储。
    assert not re.search(r" = alloca (?:i32|float)\b", ir)
    assert " = alloca [2 x i32]" in ir and "call void @putarray" in ir
    print("local_and_array.sy: scalar slots promoted, array and pointer argument preserved")


def check_dominance(temp):
    # 用独立的集合交集算法作对照，逐块核对直接支配者、支配树和支配边界。
    cpp_check(temp, "lab4/tests/dominance.cpp", ["utils/dom_analyser.cpp"])


def check_full_mem2reg(temp):
    cases = ("testcase/optimize/mem2reg/complex_phi.sy", "lab4/tests/branches_and_loops.sy")
    for case in cases:
        check_case(temp, case, opt=0)
        ir = check_case(temp, case)
        # 这两个程序的变量都能提升。跨块传值后既要去掉访存，也要在需要汇合的地方生成正确类型的 Phi。
        assert " = alloca " not in ir and " = load " not in ir and "\tstore " not in ir
        count = ir.count(" = phi ")
        assert count > 0 and " = phi i32 " in ir
        # accumulate 的 i 是整数，x 是浮点数。若所有 Phi 都硬编码为 i32，就无法正确表示后者。
        if case.endswith("branches_and_loops.sy"):
            assert " = phi float " in ir
        print(f"{Path(case).name}: llvm-as and output/exit passed, {count} phis, no stack slots or loads/stores")


def check_scalar_cse(temp):
    course = "testcase/optimize/scalar_cse/cse1.sy"
    # 比较 IR 文本中静态加法指令的条数。保留下界可防止空匹配被误判为“全部消除”。
    before = check_case(temp, course, opt=0).count(" = add i32 ")
    after = check_case(temp, course).count(" = add i32 ")
    assert 0 < after < before // 2, (before, after)
    print(f"cse1.sy: llvm-as and output/exit passed, additions {before} -> {after}")

    case = "lab4/tests/scalar_cse.sy"
    check_case(temp, case, opt=0)
    ir = check_case(temp, case)
    # 按函数截取 IR 再分别计数。只看总数 3 会漏掉一种错误，即该复用的位置留了两条，独立分支却合并成一条。
    for function, count in (("dominated", 1), ("siblings", 2)):
        body = re.search(rf"define i32 @{function}\(.*?\n\}}", ir, re.S).group()
        assert body.count(" = mul i32 ") == count
    print("scalar_cse.sy: reused dominated expressions, preserved independent sibling expressions")


def check_empty_global(temp):
    case = "testcase/functional/Advanced/74_json.sy"
    # 空初始化允许整块写成零初值，数组长度仍为五千万。两级都检查，确保关闭优化时也不会展开全部元素。
    for opt in (0, 1):
        ir = check_case(temp, case, opt=opt)
        assert "@buffer = global [50000000 x i32] zeroinitializer" in ir
        print(f"74_json.sy -O{opt}: 50,000,000-element global emitted as zeroinitializer; output/exit passed")


def check_tensor(temp):
    # 三组分别覆盖张量表达式与返回、整型和浮点运算、带动态首维的参数。
    # 浮点数按运行库的十六进制格式逐字比较，例如 0x1p-1 表示 0.5。每份答案末尾的 0 是退出码。
    cases = {
        "tensor_basic.sy": "21 24 27 30\n5 12 21 32\n1 2 0 1\n6 8 10 12\n36\n58 64 139 154\n0\n",
        "tensor_ops.sy": "4 4 4 4\n0x1p-1 0x1.2p+2 0x1p-1\n19 22 43 50\n0\n",
        "tensor_param.sy": "21\n0\n",
    }
    for name, expected in cases.items():
        for opt in (0, 1):
            check_case(temp, f"lab3/{name}", opt=opt, expected=expected)
        print(f"{name}: llvm-as and output/exit passed at -O0 and -O1")
    # 错误用例应在语义检查时拒绝。除了退出码 1，还要求诊断明确提到张量，避免把其他编译失败算成通过。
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
    # 省略参数时按 CHECKS 顺序跑全套。只查提升和公共子表达式时可用 python3 lab4/run_tests.py mem2reg cse。
    names = parser.parse_args().steps or list(CHECKS)
    if not __debug__:
        parser.error("请关闭 Python 的 -O 选项，避免跳过专项测试断言")
    for name in names:
        if name not in CHECKS:
            parser.error(f"unknown check: {name}")
    # dom 单独编译测试入口即可。其余组还依赖编译器，unreachable 也会链接 obj/ 中的目标文件。
    # 先生成解析器头文件，再让 make 按依赖补齐缺失或过期的产物。首次构建不受单个用例的 30 秒限制。
    if any(name != "dom" for name in names):
        if not (ROOT / "bin/compiler").is_file():
            print("首次构建编译器，请稍候…", flush=True)
        subprocess.run(["make", "-s", "lexer"], cwd=ROOT, check=True)
        subprocess.run(["make", "-s", "-j4", "all"], cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
    with tempfile.TemporaryDirectory(prefix="compiler-lab4-test-") as directory:
        for name in names:
            CHECKS[name](Path(directory))


if __name__ == "__main__":
    main()
