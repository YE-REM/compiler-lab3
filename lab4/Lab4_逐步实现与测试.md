# Lab4 中间代码优化逐步笔记

按 `YE-REM/compiler-lab3` 的 `lab4` 实验提交从 00 到 08 阅读，起点为 [`21b4502`][base]，验收版本为 [`eb31683`][s08]。文件路径相对于仓库根目录。下文的源码链接固定到各步的提交，因此看到的是该步完成时的代码。

Lab3 已经把 SysY 程序翻译成由函数、基本块和指令组成的 IR。Lab4 在这个 IR 上运行优化。`-O0` 直接输出未开启 Lab4 优化的 IR。`-O1` 先走下面的顺序，再由 `IRPrinter` 输出。课程脚本既检查 IR 形态，也会把 IR 编译为程序，检查输出和退出码。见 [`main.cpp` 的优化入口][pipeline]。

```text
ASTCodeGen 生成 Module
  → 构建 CFG，清理不可达代码
  → UnifyReturnPass（模块没有张量返回函数时）
  → 删除无用定义
  → 基本块内 mem2reg
  → 完整 mem2reg（按需取得支配信息）
  → 标量公共子表达式消除
  → 再次删除无用定义
  → IRPrinter
```

## 00 汇入项目指令并记录基线

[提交 `1fa637d`][s00]

**改动文件**

- `AGENTS.md` 汇入任务工作区和项目镜像中的两份项目指令。
- `lab4/results/00-baseline.txt` 保存独立源码副本的构建和 Lab3 功能测试记录。

这一步确定后续优化的对照组。课程框架已有 `FunctionPass::runOnModule`，会遍历 `Module` 的函数并调用各 Pass 的 `runOnFunction`。默认的优化入口当时只演示如何调用 `UnifyReturnPass`。后续各步都接在同一个位置。见 [基线入口][base-main]和 [`FunctionPass` 实现][function-pass]。

**测试验证**  先生成词法和语法文件并构建编译器，再用 LLVM 15 跑 `-O0` 的功能测试。Basic 为 **100/100**，Advanced 为 **99/100**。第 07 步单独追踪了这一项失败。见 [00 基线记录][r00]。

## 01 构建 CFG 并清理不可达代码

[提交 `c109fec`][s01]

**改动文件**

- `main.cpp` 在优化入口为每个函数请求 CFG，把已有的统一返回示例放在 `!hasTensorFunc` 的判断内。
- `middleend/pass/analysis/cfg.cpp` 补齐块内终结指令清理、块可达性清理和失效的 Phi 输入维护。
- `middleend/pass/analysis/analysis_manager.h` 缓存分析结果时注册对应类型的析构函数。
- `lab4/run_tests.py` 新增定向测试入口，`lab4/tests/cfg.cpp` 构造能直接检查 CFG 和 Phi 的 IR，`lab4/results/01-unreachable.txt` 记录验证结果。

`CFG::buildFromBlock` 从第 0 号块出发，只用每个块的**第一条终结指令**确定后继。找到这条指令后，把它后面的指令从块内列表移除。条件分支的两个目标相同时，先把分支换成到同一目标的无条件跳转，使前驱标号与 Phi 的输入一一对应。建图同时维护正向和反向边，`CFG::build` 只保留遍历到的块。对保留下来的块，再用新的前驱表删掉 Phi 中已经失效的标号。见 [块的保留和 Phi 清理][cfg-build]、[终结指令与后继边][cfg-walk]。

分析管理器按函数缓存 CFG。框架的 `UnifyReturnPass` 会在合并多个返回时新建出口块并改写跳转，随后调用 `AM.invalidate(function)`。新注册的析构函数会释放旧分析，下一次请求按改写后的函数重新建图。这个 Pass 产生的返回值 Phi 是合并出口所需，后面 mem2reg 插入的 Phi 则用来合并局部变量的定义。见 [分析缓存][cache]和 [统一返回示例][unify]。

**测试验证**  C++ 用例把重复分支、终结指令后的跳转和调用、失效的 Phi 输入放在一张小图里，逐项断言清理结果，并验证缓存命中和失效后的重建。课程用例中，`blockafterret.sy` 和 `instafterret.sy` 都通过 LLVM 校验和运行比对，生成的 IR 依次为 **2,384** 和 **907 字节**，都低于脚本的 8,000 字节上限。见 [CFG 用例][test-cfg]、[01 记录][r01]。

## 02 用工作列表删除无用定义

[提交 `fb8d7bf`][s02]

**改动文件**

- `middleend/pass/ir_uses.h`、`middleend/pass/ir_uses.cpp` 新增统一的操作数访问接口。
- `middleend/pass/dead_definitions.h`、`middleend/pass/dead_definitions.cpp` 定义和实现 `DeadDefinitionsPass`，`main.cpp` 接入第一轮清理。
- `lab4/run_tests.py` 新增 `dce` 检查，`lab4/tests/dead_definitions.sy`、`dead_definitions.in`、`dead_definitions.out` 保存用例、输入和预期结果，`lab4/results/02-dead-definitions.txt` 保存运行记录。

`visitOperands` 用框架的指令访问者分派到具体指令。它把输入操作数以引用交给回调，并返回指令定义的结果。例如 `load` 使用地址并定义读出的值，`store` 使用地址和值，Phi 使用每条前驱边携带的值。分支标号是控制流信息，引用计数和换值都只操作数据值。这样 DCE、mem2reg 和 CSE 可以共用一套 def/use 遍历。见 [`OperandVisitor`][uses]。

`DeadDefinitionsPass` 先数每个寄存器的使用次数，把有结果而且可删除的指令加入候选表。结果无人使用时，把指令加入工作列表。移除一条指令后，将它引用的输入各扣一次，随后处理新出现的零使用定义。因此 `x * 5 + 9` 的结果没人用时，最外层加法删掉后，它依赖的乘法和常量准备指令也能继续删掉。`call` 可能读输入或产生输出，即使返回值无人使用也会保留。`store`、`ret` 和分支本来就没有待删除的结果定义。见 [引用计数与工作列表][dce]。

**测试验证**  `dead_definitions.sy` 让两次 `getint()` 中的一次结果闲置，还包含闲置算术、全局写入和打印。`-O0` 与 `-O1` 的运行结果相同，测试计数的整数加法与乘法从 **6 条减到 1 条**，两次输入调用、全局存储相关指令和输出调用仍在。见 [用例][test-dce]、[02 记录][r02]。

## 03 基本块内的 mem2reg

[提交 `3d9af60`][s03]

**改动文件**

- `middleend/pass/mem2reg.h`、`middleend/pass/mem2reg.cpp` 新增 `LocalMem2RegPass`，`main.cpp` 在 DCE 后调用它。
- `lab4/run_tests.py` 新增 `local` 检查，`lab4/tests/local_and_array.sy`、`local_and_array.in`、`local_and_array.out` 覆盖标量和数组混用，`lab4/results/03-local-mem2reg.txt` 保存结果。

mem2reg 把局部变量的内存读写改为直接传递 SSA 值。每个 SSA 值只有一条定义指令，源程序对变量的多次赋值会成为不同的 SSA 值。Lab3 常把标量的读取写成对原地址做零偏移 `getelementptr`（GEP），再对得到的地址做 `load`。`foldIdentityGEPs` 折叠维度列表为空、只有一个立即数零下标的 GEP，使后续能看见直接访存。`collectStackSlots` 从入口块收集无数组维度的 `alloca`，遍历所有用途，只接受类型一致的直接 `load/store`。地址被传给函数、存为指针值或继续带偏移寻址时，该槽位保留在内存中。见 [零偏移 GEP 与候选收集][local-gep]。

对所有访问都落在同一块、且每次读取前已有写入的候选，`LocalMem2RegPass` 按指令顺序扫描。`store` 把写入值登记为槽位的当前值，`load` 的结果由当前值替代，最后清理对应的 `alloca/load/store` 并更新结果的使用处。比如 `store 7, p → store 9, p → load p` 可以直接用 `9`，这里还无需 Phi。见 [块内提升与替换][local-pass]。

**测试验证**  `samebb.sy` 优化后无栈槽和访存。`noloadstore.sy` 无 `alloca`，保留的 **2,642 条**访存都直接访问全局量。`local_and_array.sy` 同时验证标量栈槽已消除、`[2 x i32]` 数组分配与 `putarray` 调用仍在，输入 `7` 时输出包含 `16` 和 `2: 2 3`。见 [标量和数组混用用例][test-local]、[03 记录][r03]。

## 04 得到支配树和支配边界

[提交 `228a871`][s04]

**改动文件**

- `utils/dom_analyser.cpp` 在课程的 Lengauer–Tarjan 骨架中实现反向边表、Eval/Link、半支配者、直接支配者和支配边界。
- `lab4/tests/dominance.cpp` 新增独立参考算法，`lab4/run_tests.py` 新增 `dom` 检查，`lab4/results/04-dominance.txt` 保存结果。

从入口到块 `B` 的每条路径都经过 `A`，就说 `A` 支配 `B`。`idom(B)` 是离 `B` 最近的严格支配者，所有 `idom` 边组成支配树。若 `A` 支配 `Y` 的某个前驱且不严格支配 `Y`，`Y` 就在 `A` 的支配边界中。这正对应「一条路径携带某个定义，合流后还可能来自别的路径」的位置。已有的 `DomInfo::build` 把 CFG 的 `G_id` 转成整数邻接表，用块 0 作为入口调用 `DomAnalyzer::solve`。见 [框架的 `DomInfo`][dominfo]。

1. `solve` 建虚拟源并连接实际入口。需要反向分析时先反转原图。`build` 构造前驱表并做 DFS，序号 `0` 留给虚拟源，`-1` 标记未访问的块。`block_to_dfs` 和 `dfs_to_block` 负责在块编号与 DFS 序号间转换。
2. 逆 DFS 序遍历可达块，按前驱更新半支配序号。`dsu_find` 压缩并查集路径时维持最小半支配候选。`semi_children` 按半支配块分桶，连接 DFS 父节点后处理该父节点的桶，得到初始 `imm_dom`。
3. 正向 DFS 序修正 `imm_dom`，再据此挂出支配树。移除虚拟源后，沿每条边的起点向上爬 `idom` 链，直到终点的 `idom`，把终点加入所经节点的支配边界。见 [支配分析的 TODO 实现][dom]。

**测试验证**  C++ 用例用「反复求前驱的支配集合交集直到稳定」作为独立参考，再从集合推导直接支配者、支配树和支配边界。它比较了 **804 个图实例**，包括固定的空图、分支合流、带回边的图、反向多入口，以及 400 个随机图的正向和反向分析。三份结果都一致。这一步验证分析数据，下一步才用它改写 IR。见 [对照测试][test-dom]、[04 记录][r04]。

## 05 插入 Phi 并做跨块变量重命名

[提交 `65d7a9d`][s05]

**改动文件**

- `middleend/pass/mem2reg.h`、`middleend/pass/mem2reg.cpp` 新增完整的 `Mem2RegPass`，复用 03 步的槽位筛选。
- `main.cpp` 在块内提升后调用完整 mem2reg，并在提升后再跑一次 DCE。
- `lab4/run_tests.py` 新增 `mem2reg` 检查，`lab4/tests/branches_and_loops.sy` 与 `branches_and_loops.out` 覆盖分支合流、循环回边与浮点变量，`lab4/results/05-full-mem2reg.txt` 保存结果。

`findLiveInBlocks` 从块内先读后写的位置沿前驱反向追溯，遇到为该槽位写过值的前驱就停。若一直追到函数入口，说明存在读前没有提供值的路径，代码保留该槽位的访存。对可以提升的槽位，从各个 `store` 所在块出发寻找支配边界，只在变量进入时仍活跃的块首插入 Phi。新 Phi 本身也是定义，所以继续沿它的支配边界处理，直到没有新增 Phi。见 [活跃性与 Phi 放置][mem-live]、[跨块提升入口][mem-full]。

重命名沿支配树遍历。进入块时先把块首的 Phi 结果设为当前值，遇到 `store` 就更新它，遇到 `load` 就登记结果替换。处理完一个块，把**该块结束时的值**写进后继 Phi 对应的输入边，包括循环回边。离开支配子树时逆序恢复旧值，兄弟分支就只看到共同祖先留下的定义。最后批量处理使用替换并删除旧的访存。见 [重命名与 Phi 输入][mem-rename]。

[`choose`][test-choose] 的 `x` 在两个分支分别写入 `7` 和 `13`。`-O0` 在入口分配栈槽，两边各执行一次 `store`，汇合块执行 `load`。验收版本的 `-O1` 输出如下，Phi 按实际进入 `Block3` 的前驱选择值。

```llvm
Block1:
  %reg_8 = add i32 7, 0
  br label %Block3
Block2:
  %reg_10 = add i32 13, 0
  br label %Block3
Block3:
  %reg_13 = phi i32 [ %reg_8, %Block1 ], [ %reg_10, %Block2 ]
  ret i32 %reg_13
```

**测试验证**  课程 `complex_phi.sy` 通过运行比对，生成 **23 条 Phi**。自建用例生成 **4 条 Phi**，同时包含 `phi i32` 和 `phi float`，输出 `1307`（两条分支都被调用）和 `1`（浮点循环累加结果等于 `4.75`），退出码为 `0`。这两个优化后的 IR 都通过 LLVM 校验，且无 `alloca/load/store`。见 [05 记录][r05]。

## 06 沿支配树消除标量公共子表达式

[提交 `149cc4d`][s06]

**改动文件**

- `middleend/pass/scalar_cse.h`、`middleend/pass/scalar_cse.cpp` 新增 `ScalarCSEPass`。
- `main.cpp` 把 CSE 放在完整 mem2reg 后、最后一轮 DCE 前。
- `lab4/run_tests.py` 新增 `cse` 检查，`lab4/tests/scalar_cse.sy`、`scalar_cse.in`、`scalar_cse.out` 保存自建用例及数据，`lab4/results/06-scalar-cse.txt` 保存结果。

mem2reg 之后，重复的算术往往已经引用同一个 SSA 输入，便于比较。`scalarExpression` 用操作码、输入与结果类型、比较谓词和操作数身份作为键。整数加法、乘法等允许交换的操作会统一操作数顺序，浮点运算保持原有的操作数顺序。沿支配树遍历时，把第一个可用定义登记进 `available`。再次遇到同一个键时，复用已有值并标记当前指令为冗余。回到父块时撤销本块登记的键，避免把一个分支才有的值用到另一个分支。访存和调用保留原有执行位置。见 [表达式键][cse-key]、[支配树遍历][cse-pass]。

**测试验证**  `cse1.sy` 的 `add i32` 从整条优化链关闭时的 **1,460 条**减到开启时的 **125 条**，输出和退出码一致。自建用例专门区分两个场景。`dominated` 中公共祖先已算过 `a*b`，两条分支复用它，函数体只剩 **1 条 `mul`**。`siblings` 的两条路径各自在使用前计算一次，保留 **2 条 `mul`**。见 [自建 CSE 用例][test-cse]、[06 记录][r06]。

## 07 修复大数组的空初始化回归

[提交 `a2781cd`][s07]

**改动文件**

- `frontend/ast/visitor/sementic_check/ast_checker.cpp` 在 `checkVarInit` 中添加可变全局数组的空列表处理。
- `lab4/run_tests.py` 新增 `global-init` 检查，`lab4/results/07-empty-global-regression.txt` 保存基线失败和修复结果。

Advanced 的 `74_json.sy` 声明了 `int buffer[50000000] = {};`。基线在生成 IR 前失败。当时空初始化会落到通用流程，`attr.initList.assign` 为每个元素保存零值，随后这些属性还会同步到符号表和全局声明。修复放在维度校验之后、逐元素分配之前。对于显式空初始化的可变全局数组，保留维度并设置 `isInitialized`，让 `initList` 为空。现有 IR 打印器能用维度输出整个全零数组的 `zeroinitializer`。见 [语义检查中的分流][global-init]、[全局数组打印][global-ir]。

**测试验证**  `-O0`、`-O1` 都生成 `@buffer = global [50000000 x i32] zeroinitializer`，通过 LLVM 校验并与课程预期输出和退出码一致。两档都通过，将这个前端修复与中端优化的开关区分开。见 [07 记录][r07]。

## 08 汇总课程验证和 Lab3 回归

[提交 `eb31683`][s08]

**改动文件**

- `lab4/run_tests.py` 增加张量回归，`check_case` 支持传入预期文本，以便复用 Lab3 的原有张量样例。
- `lab4/README.md` 汇总各步及复现命令，`lab4/results/08-final-regression.txt` 保存干净构建、课程脚本和定向回归结果。

[`check_case`][test-runner] 先让本实验的编译器生成 `.ll`，用 `llvm-as-15` 校验，再通过 `clang-15 -O0` 和 x86 SysY 运行库构建可执行程序。脚本以样例输入运行，按行将标准输出和附加的退出码与 `.out` 比对。各项检查随后读取生成的 IR，检查访存、Phi、表达式数量或全局初值。这样程序能够正确执行和 Pass 确实做出预期改写都有各自的证据。

| 检查 | 结果与覆盖范围 |
| --- | --- |
| `test.py --stage llvm --opt 0` | Basic **100/100**，Advanced **100/100**，包含 07 步修复的 `74_json.sy`。 |
| `test.py --stage llvm --opt 1` | Basic **100/100**，Advanced **100/100**，覆盖开启整条优化链后的功能回归。 |
| `optimize_test.py` | 课程 **5 个用例**输出正确。其中基本 mem2reg 两例检查 `alloca` 消除，不可达代码两例检查 IR 大小。复杂 Phi 的形态由定向脚本进一步检查。 |
| `lab4/run_tests.py` | 全部定向检查通过。三个张量正例在两档优化下通过 IR 校验和运行比对，覆盖逐元素运算、矩阵乘法、张量形参和返回。`tensor_error.sy` 仍在 `-ast` 阶段被拒绝。 |

复现时在不含 Git 元数据的独立源码副本里构建。课程脚本会调用不带版本号的 `llvm-as` 和 `clang`，测试时将 LLVM 15 放到 `PATH` 前面。其 `llvm-as` 能直接解析编译器输出的 `ptr`。见 [课程优化驱动][course-runner]、[08 最终记录][r08]。

```sh
make lexer
make -j6
export PATH="/usr/lib/llvm-15/bin:$PATH"
mkdir -p test_output
python3 lab4/run_tests.py
python3 optimize_test.py
for opt in 0 1; do
    python3 test.py --group Basic --stage llvm --opt "$opt"
    python3 test.py --group Advanced --stage llvm --opt "$opt"
done
```

单独对照 Phi 和 CSE 的 IR，可以运行 `python3 lab4/run_tests.py mem2reg cse`。上面的通过记录对应 LLVM IR 与 x86 SysY 运行时，指令条数和文件大小反映生成结果的形态。

[base]: https://github.com/YE-REM/compiler-lab3/commit/21b45026fd98a964b9e612e2c8c37f82e72312d2
[s00]: https://github.com/YE-REM/compiler-lab3/commit/1fa637d207ec0898547ccc1b2b207dca6509e752
[s01]: https://github.com/YE-REM/compiler-lab3/commit/c109fec4b2ff7709fb196f2b77a10e317a1dff02
[s02]: https://github.com/YE-REM/compiler-lab3/commit/fb8d7bf42f26413939af0d7c41f3bb706246dade
[s03]: https://github.com/YE-REM/compiler-lab3/commit/3d9af609e8d1e06d597876a8866729056df1cda2
[s04]: https://github.com/YE-REM/compiler-lab3/commit/228a87157a9661fad92510be9f91d7d624e3e266
[s05]: https://github.com/YE-REM/compiler-lab3/commit/65d7a9da8db9667e209d71d0f70d8b20602189c8
[s06]: https://github.com/YE-REM/compiler-lab3/commit/149cc4dd8d8e4b4e4917361636708867697fb10a
[s07]: https://github.com/YE-REM/compiler-lab3/commit/a2781cd479e5b5162e327f52b0e689c1f0ee4da1
[s08]: https://github.com/YE-REM/compiler-lab3/commit/eb316837aaa38734edc6cc8af95d3dd371b725cf
[pipeline]: https://github.com/YE-REM/compiler-lab3/blob/eb316837aaa38734edc6cc8af95d3dd371b725cf/main.cpp#L334
[base-main]: https://github.com/YE-REM/compiler-lab3/blob/21b45026fd98a964b9e612e2c8c37f82e72312d2/main.cpp#L322
[function-pass]: https://github.com/YE-REM/compiler-lab3/blob/21b45026fd98a964b9e612e2c8c37f82e72312d2/interfaces/middleend/pass.cpp#L7
[cfg-build]: https://github.com/YE-REM/compiler-lab3/blob/c109fec4b2ff7709fb196f2b77a10e317a1dff02/middleend/pass/analysis/cfg.cpp#L14
[cfg-walk]: https://github.com/YE-REM/compiler-lab3/blob/c109fec4b2ff7709fb196f2b77a10e317a1dff02/middleend/pass/analysis/cfg.cpp#L93
[cache]: https://github.com/YE-REM/compiler-lab3/blob/c109fec4b2ff7709fb196f2b77a10e317a1dff02/middleend/pass/analysis/analysis_manager.h#L64
[unify]: https://github.com/YE-REM/compiler-lab3/blob/c109fec4b2ff7709fb196f2b77a10e317a1dff02/middleend/pass/unify_return.cpp#L17
[test-cfg]: https://github.com/YE-REM/compiler-lab3/blob/c109fec4b2ff7709fb196f2b77a10e317a1dff02/lab4/tests/cfg.cpp#L15
[uses]: https://github.com/YE-REM/compiler-lab3/blob/fb8d7bf42f26413939af0d7c41f3bb706246dade/middleend/pass/ir_uses.cpp#L9
[dce]: https://github.com/YE-REM/compiler-lab3/blob/fb8d7bf42f26413939af0d7c41f3bb706246dade/middleend/pass/dead_definitions.cpp#L8
[test-dce]: https://github.com/YE-REM/compiler-lab3/blob/fb8d7bf42f26413939af0d7c41f3bb706246dade/lab4/tests/dead_definitions.sy
[local-gep]: https://github.com/YE-REM/compiler-lab3/blob/3d9af609e8d1e06d597876a8866729056df1cda2/middleend/pass/mem2reg.cpp#L23
[local-pass]: https://github.com/YE-REM/compiler-lab3/blob/3d9af609e8d1e06d597876a8866729056df1cda2/middleend/pass/mem2reg.cpp#L97
[test-local]: https://github.com/YE-REM/compiler-lab3/blob/3d9af609e8d1e06d597876a8866729056df1cda2/lab4/tests/local_and_array.sy
[dominfo]: https://github.com/YE-REM/compiler-lab3/blob/228a87157a9661fad92510be9f91d7d624e3e266/middleend/pass/analysis/dominfo.cpp#L12
[dom]: https://github.com/YE-REM/compiler-lab3/blob/228a87157a9661fad92510be9f91d7d624e3e266/utils/dom_analyser.cpp#L41
[test-dom]: https://github.com/YE-REM/compiler-lab3/blob/228a87157a9661fad92510be9f91d7d624e3e266/lab4/tests/dominance.cpp#L13
[mem-live]: https://github.com/YE-REM/compiler-lab3/blob/65d7a9da8db9667e209d71d0f70d8b20602189c8/middleend/pass/mem2reg.cpp#L97
[mem-full]: https://github.com/YE-REM/compiler-lab3/blob/65d7a9da8db9667e209d71d0f70d8b20602189c8/middleend/pass/mem2reg.cpp#L167
[mem-rename]: https://github.com/YE-REM/compiler-lab3/blob/65d7a9da8db9667e209d71d0f70d8b20602189c8/middleend/pass/mem2reg.cpp#L218
[test-choose]: https://github.com/YE-REM/compiler-lab3/blob/65d7a9da8db9667e209d71d0f70d8b20602189c8/lab4/tests/branches_and_loops.sy#L1
[cse-key]: https://github.com/YE-REM/compiler-lab3/blob/149cc4dd8d8e4b4e4917361636708867697fb10a/middleend/pass/scalar_cse.cpp#L15
[cse-pass]: https://github.com/YE-REM/compiler-lab3/blob/149cc4dd8d8e4b4e4917361636708867697fb10a/middleend/pass/scalar_cse.cpp#L75
[test-cse]: https://github.com/YE-REM/compiler-lab3/blob/149cc4dd8d8e4b4e4917361636708867697fb10a/lab4/tests/scalar_cse.sy
[global-init]: https://github.com/YE-REM/compiler-lab3/blob/a2781cd479e5b5162e327f52b0e689c1f0ee4da1/frontend/ast/visitor/sementic_check/ast_checker.cpp#L432
[global-ir]: https://github.com/YE-REM/compiler-lab3/blob/a2781cd479e5b5162e327f52b0e689c1f0ee4da1/middleend/module/ir_instruction.cpp#L70
[test-runner]: https://github.com/YE-REM/compiler-lab3/blob/eb316837aaa38734edc6cc8af95d3dd371b725cf/lab4/run_tests.py#L27
[course-runner]: https://github.com/YE-REM/compiler-lab3/blob/eb316837aaa38734edc6cc8af95d3dd371b725cf/optimize_test.py#L82
[r00]: https://github.com/YE-REM/compiler-lab3/blob/1fa637d207ec0898547ccc1b2b207dca6509e752/lab4/results/00-baseline.txt
[r01]: https://github.com/YE-REM/compiler-lab3/blob/c109fec4b2ff7709fb196f2b77a10e317a1dff02/lab4/results/01-unreachable.txt
[r02]: https://github.com/YE-REM/compiler-lab3/blob/fb8d7bf42f26413939af0d7c41f3bb706246dade/lab4/results/02-dead-definitions.txt
[r03]: https://github.com/YE-REM/compiler-lab3/blob/3d9af609e8d1e06d597876a8866729056df1cda2/lab4/results/03-local-mem2reg.txt
[r04]: https://github.com/YE-REM/compiler-lab3/blob/228a87157a9661fad92510be9f91d7d624e3e266/lab4/results/04-dominance.txt
[r05]: https://github.com/YE-REM/compiler-lab3/blob/65d7a9da8db9667e209d71d0f70d8b20602189c8/lab4/results/05-full-mem2reg.txt
[r06]: https://github.com/YE-REM/compiler-lab3/blob/149cc4dd8d8e4b4e4917361636708867697fb10a/lab4/results/06-scalar-cse.txt
[r07]: https://github.com/YE-REM/compiler-lab3/blob/a2781cd479e5b5162e327f52b0e689c1f0ee4da1/lab4/results/07-empty-global-regression.txt
[r08]: https://github.com/YE-REM/compiler-lab3/blob/eb316837aaa38734edc6cc8af95d3dd371b725cf/lab4/results/08-final-regression.txt
