# Lab4 中间代码优化

代码从 `YE-REM/compiler-lab3` 的 `main` 开始，沿用课程的 `FunctionPass`、`Analysis::Manager` 和中端 IR。优化在 AST 生成 IR 后执行，由 `-O1` 开启。自选项采用标量公共子表达式消除。

[Lab4 逐步实现与测试笔记](Lab4_逐步实现与测试.md)按提交讲解文件改动、关键代码和测试覆盖。

| 步骤 | 实现 | 验证记录 |
| --- | --- | --- |
| 00 | 汇入项目 `AGENTS.md`，记录 Lab3 基线 | [00-baseline.txt](results/00-baseline.txt) |
| 01 | 清理 CFG 中的不可达块和终结指令后的代码，移除失效的 Phi 输入 | [01-unreachable.txt](results/01-unreachable.txt) |
| 02 | 用工作列表删除无用定义，保留调用、写内存和终结指令 | [02-dead-definitions.txt](results/02-dead-definitions.txt) |
| 03 | 折叠零偏移 GEP，将基本块内的局部标量访存替换成 SSA 值 | [03-local-mem2reg.txt](results/03-local-mem2reg.txt) |
| 04 | 在框架 TODO 中补齐 Lengauer–Tarjan 支配分析 | [04-dominance.txt](results/04-dominance.txt) |
| 05 | 在支配边界放置活跃变量的 Phi，沿支配树重命名 | [05-full-mem2reg.txt](results/05-full-mem2reg.txt) |
| 06 | 沿支配树复用已经计算过的相同标量表达式 | [06-scalar-cse.txt](results/06-scalar-cse.txt) |
| 07 | 为显式空初始化的可变全局数组保留紧凑表示，修复基线中的编译失败 | [07-empty-global-regression.txt](results/07-empty-global-regression.txt) |
| 08 | 运行课程脚本、定向用例和 Lab3 回归 | [08-final-regression.txt](results/08-final-regression.txt) |

mem2reg 提升地址未逃逸、按同一类型直接访问的局部标量。存在先读后写路径的槽位沿用访存语义。标量 CSE 在已有定义支配重复定义时复用该值，适用于标量算术、比较和转换。

## 复现测试

从仓库根目录运行以下任意命令。首次运行会先执行 `make lexer`，再用 `make -j4 all` 构建编译器。之后由 Make 检查依赖并增量编译。需要安装项目构建工具、`clang-15` 和 `llvm-as-15`。

```sh
python3 optimize_test.py
python3 lab4/run_tests.py local mem2reg unreachable dce
python3 lab4/run_tests.py cse
```

`optimize_test.py` 自动创建 `test_output/`，保留六个程序的 `.ll` 文件。`basic_mem2reg` 检查栈槽，`eliUnreachablebb` 检查 IR 大小。`mem2reg` 和 `scalar_cse` 在这里检查输出与退出码，另由专项脚本检查 Phi、访存和重复运算。专项脚本在临时目录检查 IR 和程序结果，省略参数时运行全部八组。任一检查失败时，脚本返回非零退出码。

### 手动构建和完整回归

在独立源码副本的根目录运行下列命令。课程脚本调用不带版本号的工具，下面将它们指向支持 `ptr` 的 LLVM 15。定向脚本直接使用 `llvm-as-15` 和 `clang-15`，检查能否生成合法 IR、程序输出和退出码，以及优化后的 IR 形态。

```sh
make clean-lexer
make lexer
make -j6
export PATH="/usr/lib/llvm-15/bin:$PATH"
mkdir -p test_output
python3 lab4/run_tests.py
python3 optimize_test.py
for level in 0 1; do
    python3 test.py --group Basic --stage llvm --opt "$level"
    python3 test.py --group Advanced --stage llvm --opt "$level"
done
```

可单独运行 `python3 lab4/run_tests.py local`、`python3 lab4/run_tests.py dom` 或 `python3 lab4/run_tests.py mem2reg cse`。自行构造的 SysY 测试及预期结果位于 [tests](tests)，课程原始测例位于 [testcase/optimize](../testcase/optimize)。
