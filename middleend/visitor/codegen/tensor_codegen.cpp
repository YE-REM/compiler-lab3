// B14 【讲解】 使用 AST 节点、模块及 IR 构造接口的声明。
#include <middleend/visitor/codegen/ast_codegen.h>
// B14 【讲解】 通过框架的 ASSERT 和 ERROR 检查中端内部前置条件。
#include <debug.h>

// B14 【讲解】 与 ASTCodeGen 一样位于 ME 命名空间，直接构造中端指令对象。
namespace ME
{
    /* B16 【讲解】
     * B16 张量表达式的 shape 可写成 [-1,3]，第二维宽度 3 已知。此时先用结果地址在 tensorFirstDims 查实际首维。若形状是 [2,3]，直接取得立即数 2。
     */
    // B16 【讲解】 输入为某个张量值的地址编号和前端保存的形状。
    Operand* ASTCodeGen::tensorFirstDim(size_t reg, const std::vector<int>& dims)
    {
        // B16 【讲解】 调用方应提供非空张量形状，因为首维与尾维推导都依赖该向量。
        ASSERT(!dims.empty() && "tensor has no shape");
        // B16 【讲解】 正的静态首维可立即包装成 i32 常量操作数，无需生成运行时查询。
        if (dims.front() > 0) return getImmeI32Operand(dims.front());
        // B16 【讲解】 首维带动态标记时，从地址映射取出实参长度。at 也能发现调用方漏传元数据。
        return tensorFirstDims.at(reg);
    }

    /* B16 【讲解】
     * B16 长度可能需要在入口乘一个常数，动态缓冲区随后也放在入口。若入口已有 br，按生成次序将新指令排在 br 前面。
     */
    // B16 【讲解】 inst 是已经构造的指令。这个辅助函数负责选择在入口中的位置。
    void ASTCodeGen::insertBeforeEntryTerminator(Instruction* inst)
    {
        // B16 【讲解】 取当前函数的入口基本块，编号 0 由 Function 首次 createBlock 保证。
        auto* entry = getBlock(0);
        // B16 【讲解】 默认插入在现有指令之后。
        auto pos = entry->insts.end();
        // B16 【讲解】 如果最后一条已经是 ret 或 br，就把插入位置前移到该终结指令之前。
        if (!entry->insts.empty() && entry->insts.back()->isTerminator()) --pos;
        // B16 【讲解】 把指令实际放入入口的指令序列，保持终结指令仍在块尾。
        entry->insts.insert(pos, inst);
    }

    /* B16 【讲解】
     * B16 对 [M,3,4]，每一片含 12 个元素。这里得到 M*12，可作为 alloca 的元素数或复制循环的界。GEP 会按元素类型换算地址。
     */
    // B16 【讲解】 first 表示实际首维，dims 中其余项为已知尾维。
    Operand* ASTCodeGen::tensorElementCount(Operand* first, const std::vector<int>& dims)
    {
        // B16 【讲解】 空的尾维积为 1，例如一维张量的元素数就是首维长度。
        int stride = 1;
        // B16 【讲解】 从索引 1 开始连乘，避免把动态首维占位值乘进去。
        for (size_t i = 1; i < dims.size(); ++i) stride *= dims[i];
        // B16 【讲解】 静态形状在编译期直接算出总元素数，返回立即数。
        if (dims.front() > 0) return getImmeI32Operand(dims.front() * stride);
        // B16 【讲解】 没有尾维扩张时直接用已有长度操作数。
        if (stride == 1) return first;
        // 动态首维来自参数寄存器，乘法和临时缓冲区都可放在入口。
        // B16 【讲解】 取一个新寄存器作为动态 total 的定义位置，并包装成 Operand*。
        auto* count = getRegOperand(getNewRegId());
        // B16 【讲解】 构造 i32 乘法，插到入口终结指令之前。
        insertBeforeEntryTerminator(new ArithmeticInst(Operator::MUL, DataType::I32,
            // B16 【讲解】 输入为实际长度和编译期已算好的尾维积，count 接收结果。
            first, getImmeI32Operand(stride), count));
        // B16 【讲解】 把 count 操作数交给临时分配和循环条件使用。
        return count;
    }

    // B16 【讲解】 元素类型和数量共同决定临时存储所需的布局。
    size_t ASTCodeGen::allocateTensorTemp(DataType elem, Operand* count)
    {
        // B16 【讲解】 为 alloca 产生的地址预留寄存器编号。
        size_t reg = getNewRegId();
        // B16 【讲解】 用标量元素类型构造 AllocaInst，dims 采用默认的空向量。
        auto* alloc = new AllocaInst(elem, getRegOperand(reg));
        // B16 【讲解】 将实际元素数量存入 elementCount。它可以是立即数，也可以是运行时寄存器。
        alloc->elementCount = count;
        // B16 【讲解】 在已生成的入口长度计算之后、入口终结指令之前插入这个 alloca。
        insertBeforeEntryTerminator(alloc);
        // B16 【讲解】 返回临时缓冲区的基址编号，供线性 GEP 取元素。
        return reg;
    }

    /* B16 【讲解】
     * B16 形状检查关心两个运行时长度是否相等。静态秩、尾维和元素类型由前端检查。成功路径将执行后续复制或运算。
     */
    // B16 【讲解】 该检查按 i32 比较两个候选长度操作数。
    void ASTCodeGen::requireSameTensorExtent(Operand* lhs, Operand* rhs)
    {
        // B16 【讲解】 两侧已引用同一个 Operand 对象时，可共享长度，生成阶段直接返回。
        if (lhs == rhs) return;
        // B16 【讲解】 给长度比较的 i1 结果分配编号。
        size_t cond = getNewRegId();
        // B16 【讲解】 构造 icmp eq i32。输入是两个实际长度，输出为 cond。
        insert(new IcmpInst(DataType::I32, ICmpOp::EQ, lhs, rhs, getRegOperand(cond)));
        // B16 【讲解】 创建匹配时继续执行的基本块。
        auto* ok = createBlock();
        // B16 【讲解】 创建长度不匹配的失败块。
        auto* fail = createBlock();
        // B16 【讲解】 把已有当前块连向两个目标，运行时按 cond 选择。
        insert(createBranchInst(cond, ok->blockId, fail->blockId));
        // B16 【讲解】 切到失败块构造错误路径。
        curBlock = fail;
        // B16 【讲解】 生成 void 调用，长度失配执行到这里会触发 trap。
        insert(createCallInst(DataType::VOID, "llvm.trap"));
        // B16 【讲解】 为失败块补形式上的终结跳转。实际执行到 trap 时会中止。
        insert(createBranchInst(ok->blockId));
        // B16 【讲解】 选择匹配块作为剩余计算的插入点。
        curBlock = ok;
    }

    /* B16 【讲解】
     * B16 整张量复制有 cond、body、end 三个块。i 从 0 起，每轮从 src[i] 读到一个元素，再写 dst[i]。动态首维参与检查和循环界。
     */
    // B16 【讲解】 参数的前两项分别为目标和源基址，elem 给出双方共享的元素类型。
    void ASTCodeGen::emitTensorAssign(size_t dstReg, size_t srcReg, DataType elem,
        // B16 【讲解】 目标与源形状分别用于找回各自的实际首维。
        const std::vector<int>& dstDims, const std::vector<int>& srcDims)
    {
        // B16 【讲解】 用目标地址与目标形状取实际首维。
        Operand* dstFirst = tensorFirstDim(dstReg, dstDims);
        // B16 【讲解】 从源地址恢复其首维并与目标比较。成功部分之后才访问元素。
        requireSameTensorExtent(dstFirst, tensorFirstDim(srcReg, srcDims));
        // B16 【讲解】 同形状时用目标的首维和尾维得到待复制的元素数。
        Operand* total = tensorElementCount(dstFirst, dstDims);
        // B14 【讲解】 分配循环计数的 i32 槽。分配位于入口，槽的初始化在复制开始的位置。
        size_t ivPtr = newEntryAlloca(DataType::I32);
        // B14 【讲解】 把 i=0 写到槽中，每次执行这段复制都会重置计数。
        insert(createStoreInst(DataType::I32, getImmeI32Operand(0), getRegOperand(ivPtr)));

        // B14 【讲解】 创建复制循环的条件块。
        Block* condBB = createBlock();
        // B14 【讲解】 创建完成一次元素读取、写入和递增的循环体。
        Block* bodyBB = createBlock();
        // B14 【讲解】 创建复制完成后继续运行的出口。
        Block* endBB  = createBlock();
        // B14 【讲解】 让准备流程结束后先跳向条件检查。
        insert(createBranchInst(condBB->blockId));

        // B14 【讲解】 后续比较指令写在循环条件块。
        curBlock = condBB;
        // B14 【讲解】 给本次读取的下标值预留编号。
        size_t ivReg = getNewRegId();
        // B14 【讲解】 从 ivPtr 读取当前 i。
        insert(createLoadInst(DataType::I32, getRegOperand(ivPtr), ivReg));
        // B14 【讲解】 给比较指令的 i1 结果预留编号。
        size_t cond = getNewRegId();
        // B16 【讲解】 用有符号 i32 比较 i<total，total 来自实际形状。
        insert(new IcmpInst(DataType::I32, ICmpOp::SLT, getRegOperand(ivReg), total, getRegOperand(cond)));
        // B14 【讲解】 条件为真时复制当前元素，为假时结束复制。
        insert(createBranchInst(cond, bodyBB->blockId, endBB->blockId));

        // B14 【讲解】 从 bodyBB 开始生成一次迭代。
        curBlock = bodyBB;
        // B14 【讲解】 从源基址和当前 i 得到 src[i] 的元素地址。
        size_t ptrSrc = emitElementPtr(srcReg, elem, ivReg);
        // B14 【讲解】 给即将读出的元素值留下结果编号。
        size_t val    = getNewRegId();
        // B14 【讲解】 按 elem 类型从 src[i] 地址装载一个元素。
        insert(createLoadInst(elem, getRegOperand(ptrSrc), val));
        // B14 【讲解】 从目标基址和同一 i 得到 dst[i] 的地址。
        size_t ptrDst = emitElementPtr(dstReg, elem, ivReg);
        // B14 【讲解】 将刚读出的值按 elem 类型存入目标。
        insert(createStoreInst(elem, val, getRegOperand(ptrDst)));
        // B14 【讲解】 为循环变量的下一个值预留编号。
        size_t next = getNewRegId();
        // B14 【讲解】 发出 i+1 的 i32 加法。工厂将左操作数 1 包装成立即数。
        insert(createArithmeticI32Inst_ImmeLeft(Operator::ADD, 1, ivReg, next));
        // B14 【讲解】 将 i+1 写回计数槽。
        insert(createStoreInst(DataType::I32, next, getRegOperand(ivPtr)));
        // B14 【讲解】 连回 condBB，按更新后的计数判断下一轮。
        insert(createBranchInst(condBB->blockId));

        // B14 【讲解】 将访问器的插入点设为复制结束的块。
        curBlock = endBB;
    }

    /* B14 【讲解】
     * B14 一元结果分配到独立缓冲区。源码一元正号逐项沿用原值，一元负号在每项上生成 0-x。末尾产出结果地址。
     */
    // B14 【讲解】 一元运算从 UnaryExpr 的结果属性和子节点得到布局及操作数。
    void ASTCodeGen::emitTensorUnary(FE::AST::UnaryExpr& node, Module* m)
    {
        // B14 【讲解】 获取已检查的一元结果形状。
        const auto& dims = node.attr.val.value.dims;
        // B14 【讲解】 取结果使用的 LLVM 元素类型，同时用于输入 load 和输出 store。
        DataType elem = convert(node.attr.val.value.type);
        // B14 【讲解】 先访问一元子表达式，得到源张量首元素地址编号。
        size_t src = genExpr(*node.expr, m);
        // B16 【讲解】 以源地址与继承的 shape 查出实际首维。
        Operand* first = tensorFirstDim(src, dims);
        // B16 【讲解】 用实际首维和尾维计算需要遍历的元素数。
        Operand* total = tensorElementCount(first, dims);
        // B16 【讲解】 分配结果缓冲，保证每个派生元素有自己的位置。
        size_t tmpBase = allocateTensorTemp(elem, total);
        // B14 【讲解】 分配用于遍历元素的 i32 计数槽。
        size_t ivPtr = newEntryAlloca(DataType::I32);
        // B14 【讲解】 在这次一元表达式的起始路径将 i 置零。
        insert(createStoreInst(DataType::I32, getImmeI32Operand(0), getRegOperand(ivPtr)));

        // B14 【讲解】 创建控制 i<total 的块。
        Block* condBB = createBlock();
        // B14 【讲解】 创建读取、计算和写入单个元素的块。
        Block* bodyBB = createBlock();
        // B14 【讲解】 创建结束后交付结果地址的出口块。
        Block* endBB  = createBlock();
        // B14 【讲解】 从准备阶段跳到第一次判定。
        insert(createBranchInst(condBB->blockId));

        // B14 【讲解】 切到 condBB，开始生成循环比较。
        curBlock = condBB;
        // B14 【讲解】 新编号用于接收当前 i。
        size_t ivReg = getNewRegId();
        // B14 【讲解】 从 ivPtr 读取本轮下标值。
        insert(createLoadInst(DataType::I32, getRegOperand(ivPtr), ivReg));
        // B14 【讲解】 为比较指令的 i1 输出保留编号。
        size_t cond = getNewRegId();
        // B16 【讲解】 比较 i 与按实际 shape 得到的 total。
        insert(new IcmpInst(DataType::I32, ICmpOp::SLT, getRegOperand(ivReg), total, getRegOperand(cond)));
        // B14 【讲解】 有剩余元素时执行 body，全部处理完则进 end。
        insert(createBranchInst(cond, bodyBB->blockId, endBB->blockId));

        // B14 【讲解】 切到循环体的插入点。
        curBlock = bodyBB;
        // B14 【讲解】 用源基址与下标 i 定位当前输入元素。
        size_t pSrc = emitElementPtr(src, elem, ivReg);
        // B14 【讲解】 为 load 定义的值指定新编号。
        size_t val  = getNewRegId();
        // B14 【讲解】 将该元素按 elem 类型读到 val。
        insert(createLoadInst(elem, getRegOperand(pSrc), val));
        // B14 【讲解】 一元正号路径默认可直接传递读出的值。
        size_t res = val;
        // B14 【讲解】 一元负号则需要发出逐元素的取负运算。
        if (node.op == FE::AST::Operator::SUB)
        {
            // B14 【讲解】 为取负结果再分配一个编号。
            res = getNewRegId();
            // B14 【讲解】 浮点和整数有不同的 LLVM 运算符与零字面量。
            if (elem == DataType::F32)
                // B14 【讲解】 用 float 的 fsub 生成 0.0f-x。
                insert(createArithmeticF32Inst_ImmeLeft(Operator::FSUB, 0.0f, val, res));
            else
                // B14 【讲解】 用 i32 的 sub 生成 0-x。
                insert(createArithmeticI32Inst_ImmeLeft(Operator::SUB, 0, val, res));
        }
        // B14 【讲解】 以同一 i 定位临时缓冲区中的输出位置。
        size_t pDst = emitElementPtr(tmpBase, elem, ivReg);
        // B14 【讲解】 按元素类型写入算出的值。
        insert(createStoreInst(elem, res, getRegOperand(pDst)));

        // B14 【讲解】 下次循环需要独立的 i+1 结果编号。
        size_t next = getNewRegId();
        // B14 【讲解】 计算下一个元素下标。
        insert(createArithmeticI32Inst_ImmeLeft(Operator::ADD, 1, ivReg, next));
        // B14 【讲解】 把更新后的下标存回计数槽。
        insert(createStoreInst(DataType::I32, next, getRegOperand(ivPtr)));
        // B14 【讲解】 接回 condBB，检查新下标是否还落在范围内。
        insert(createBranchInst(condBB->blockId));

        // B14 【讲解】 循环完成后，让后续指令生成在 endBB。
        curBlock = endBB;
        // B16 【讲解】 给临时缓冲区发一个零偏移 GEP，使它的地址成为最后定义的编号。
        size_t result = emitElementPtrImme(tmpBase, elem, 0);
        // B16 【讲解】 动态首维随这一份新地址提交给外层表达式，长度本身与输入一致。
        if (dims.front() < 0) tensorFirstDims[result] = first;
    }

    /* B14 【讲解】
     * B14 a*two() 的 a 和 two() 都在逐元素循环之前生成。运行时 two() 只调用一次，循环复用这个标量结果。标量在左侧时也维持运算数顺序。
     */
    // B14 【讲解】 从二元节点本身和两个操作数读取形状及类型，派发逐元素实现。
    void ASTCodeGen::emitTensorElementwise(FE::AST::BinaryExpr& node, Module* m)
    {
        // B14 【讲解】 attrs 中的 dims 是语义阶段推导出的结果 shape，决定临时存储的形状。
        const auto& dims = node.attr.val.value.dims;
        // B14 【讲解】 获取结果的 LLVM 元素类型。算术与最终写入使用该类型。
        DataType elem = convert(node.attr.val.value.type);
        // B14 【讲解】 确认左侧整体表达式是否是张量，用于区分地址与标量值。
        bool lhsTensor = node.lhs->attr.val.value.isTensor;
        // B14 【讲解】 右侧单独做同样判断，以保留运算数顺序。
        bool rhsTensor = node.rhs->attr.val.value.isTensor;
        // B14 【讲解】 左右张量的结果地址分别放在这两个编号中。
        size_t lhsReg = 0, rhsReg = 0;
        // B14 【讲解】 为可能的左右标量结果准备编号。
        size_t scalarL = 0, scalarR = 0;
        // B14 【讲解】 左侧有 shape 时，按张量结果约定访问。
        if (lhsTensor)
            // B14 【讲解】 左张量访问完成后，最新编号是它的元素基址。
            lhsReg = genExpr(*node.lhs, m);
        else
        {
            // B14 【讲解】 左侧是标量时先求出标量值，运行时位于进入元素循环之前。
            scalarL = genExpr(*node.lhs, m);
            // B14 【讲解】 从左表达式属性读取它的 LLVM 标量类型。
            DataType st = convert(node.lhs->attr.val.value.type);
            // B14 【讲解】 类型与结果元素一致时可直接复用寄存器。
            if (st != elem)
            {
                // B14 【讲解】 否则构造从标量类型到张量元素类型的转换指令列表。
                auto conv = createTypeConvertInst(st, elem, scalarL);
                // B14 【讲解】 将转换按依赖顺序追加到当前块，此时左操作数已经定义。
                for (auto& inst : conv) insert(inst);
                // B14 【讲解】 最后一条转换定义的编号替换原来的标量值编号。
                scalarL = getMaxReg();
            }
        }
        // B14 【讲解】 读取右操作数的形状标志，决定用地址还是标量结果。
        if (rhsTensor)
            // B14 【讲解】 访问右张量，记录它的元素基址。
            rhsReg = genExpr(*node.rhs, m);
        else
        {
            // B14 【讲解】 右侧标量也只在循环前求一次，可以包含有副作用的函数调用。
            scalarR = genExpr(*node.rhs, m);
            // B14 【讲解】 读右标量的 LLVM 类型。
            DataType st = convert(node.rhs->attr.val.value.type);
            // B14 【讲解】 与结果元素类型不一致时走转换路径。
            if (st != elem)
            {
                // B14 【讲解】 根据 st 和 elem 得到将要追加的指令序列。
                auto conv = createTypeConvertInst(st, elem, scalarR);
                // B14 【讲解】 在右操作数生成结束后的 curBlock 插入各项转换。
                for (auto& inst : conv) insert(inst);
                // B14 【讲解】 更新右标量编号，后续每轮使用转换后的值。
                scalarR = getMaxReg();
            }
        }

        // B16 【讲解】 左侧有张量时，从它的地址元数据获取总形状的首维。
        Operand* first = lhsTensor ? tensorFirstDim(lhsReg, node.lhs->attr.val.value.dims)
                                   // B16 【讲解】 左侧是标量时，首维由右侧张量提供。
                                   : tensorFirstDim(rhsReg, node.rhs->attr.val.value.dims);
        // B16 【讲解】 只有双方均为张量时，才存在两份实际首维需要对照。
        if (lhsTensor && rhsTensor)
            // B16 【讲解】 取右侧实际首维作比较。生成器继续在匹配块发出计算指令。
            requireSameTensorExtent(first, tensorFirstDim(rhsReg, node.rhs->attr.val.value.dims));
        // B16 【讲解】 用选定的首维结合结果尾维，得到逐元素循环的上界和临时区的元素数。
        Operand* total = tensorElementCount(first, dims);
        // B16 【讲解】 创建用于逐元素运算的连续临时区。
        size_t tmpBase = allocateTensorTemp(elem, total);
        // B14 【讲解】 给线性下标分配 i32 地址槽。
        size_t ivPtr = newEntryAlloca(DataType::I32);
        // B14 【讲解】 每次执行到这个表达式时，将下标置为 0。
        insert(createStoreInst(DataType::I32, getImmeI32Operand(0), getRegOperand(ivPtr)));

        /* B14 【讲解】
         * B14 成功完成动态检查后，建立线性循环。每轮下标相同，两个张量各取同一位置，标量直接用预先求得的寄存器。
         */
        // B14 【讲解】 创建循环条件判断块。
        Block* condBB = createBlock();
        // B14 【讲解】 创建完成拿值、运算和写入的循环体。
        Block* bodyBB = createBlock();
        // B14 【讲解】 创建所有元素算完后到达的出口。
        Block* endBB  = createBlock();
        // B14 【讲解】 将循环前的准备步骤连入条件块。
        insert(createBranchInst(condBB->blockId));

        // B14 【讲解】 改用 condBB 作为比较的插入点。
        curBlock = condBB;
        // B14 【讲解】 分配当前下标的结果编号。
        size_t ivReg = getNewRegId();
        // B14 【讲解】 从计数槽读取 i。
        insert(createLoadInst(DataType::I32, getRegOperand(ivPtr), ivReg));
        // B14 【讲解】 为循环条件的 i1 比较结果准备编号。
        size_t cond = getNewRegId();
        // B16 【讲解】 按 i<total 决定是否还有元素要计算。
        insert(new IcmpInst(DataType::I32, ICmpOp::SLT, getRegOperand(ivReg), total, getRegOperand(cond)));
        // B14 【讲解】 真进 body，假进 end。
        insert(createBranchInst(cond, bodyBB->blockId, endBB->blockId));

        // B14 【讲解】 切换插入点，生成这一轮的两个输入值。
        curBlock = bodyBB;
        // B14 【讲解】 左侧为标量时，每轮使用前面已经求出的左值。
        size_t lval = scalarL;
        // B14 【讲解】 右侧为标量时同理，默认保留预先求出的右值。
        size_t rval = scalarR;
        // B14 【讲解】 左侧是张量时，循环内才需要得到当前项的值。
        if (lhsTensor)
        {
            // B14 【讲解】 从左基址加 i，算出当前元素的地址。
            size_t p = emitElementPtr(lhsReg, elem, ivReg);
            // B14 【讲解】 为左元素的 load 分配结果编号。
            lval = getNewRegId();
            // B14 【讲解】 以 elem 类型读取该元素，替代本轮默认的左标量寄存器。
            insert(createLoadInst(elem, getRegOperand(p), lval));
        }
        // B14 【讲解】 右侧是张量时也按同一线性下标读取。
        if (rhsTensor)
        {
            // B14 【讲解】 计算右张量对应元素的地址。
            size_t p = emitElementPtr(rhsReg, elem, ivReg);
            // B14 【讲解】 为右元素的 load 分配结果编号。
            rval = getNewRegId();
            // B14 【讲解】 以 elem 类型读右项，使右值顺序和源码一致。
            insert(createLoadInst(elem, getRegOperand(p), rval));
        }

        // B14 【讲解】 在生成阶段准备单个元素使用的 LLVM 运算符。
        Operator op = Operator::ADD;
        // B14 【讲解】 根据源码二元运算符决定最终 opcode。
        switch (node.op)
        {
            // B14 【讲解】 加法按元素类型选择 fadd 或整数 add。
            case FE::AST::Operator::ADD: op = elem == DataType::F32 ? Operator::FADD : Operator::ADD; break;
            // B14 【讲解】 减法按元素类型选择 fsub 或整数 sub，并保留左减右。
            case FE::AST::Operator::SUB: op = elem == DataType::F32 ? Operator::FSUB : Operator::SUB; break;
            // B14 【讲解】 乘法按元素类型选择 fmul 或整数 mul。
            case FE::AST::Operator::MUL: op = elem == DataType::F32 ? Operator::FMUL : Operator::MUL; break;
            // B14 【讲解】 用 fdiv 做浮点除法，用整数除法 opcode 做整数除法。
            case FE::AST::Operator::DIV: op = elem == DataType::F32 ? Operator::FDIV : Operator::DIV; break;
            // B14 【讲解】 余数走整数 MOD，张量元素类型的合法性已由前端限制。
            case FE::AST::Operator::MOD: op = Operator::MOD; break;
            // B14 【讲解】 语义阶段未允许的运算符落到中端内部错误出口。
            default: ERROR("Unsupported tensor binary operator");
        }

        // B14 【讲解】 为单个输出元素预留结果编号。
        size_t res = getNewRegId();
        // B14 【讲解】 将两侧按实际操作数顺序交给 ArithmeticInst，插入循环体。
        insert(new ArithmeticInst(op, elem, getRegOperand(lval), getRegOperand(rval), getRegOperand(res)));
        // B14 【讲解】 用同样的 i 在临时结果区得到写入位置。
        size_t dstPtr = emitElementPtr(tmpBase, elem, ivReg);
        // B14 【讲解】 以该元素类型将计算结果写进目标地址。
        insert(createStoreInst(elem, res, getRegOperand(dstPtr)));

        // B14 【讲解】 为递增后的下标分配编号。
        size_t next = getNewRegId();
        // B14 【讲解】 计算 i+1，为下一次循环条件准备输入。
        insert(createArithmeticI32Inst_ImmeLeft(Operator::ADD, 1, ivReg, next));
        // B14 【讲解】 更新 i 的存储槽。
        insert(createStoreInst(DataType::I32, next, getRegOperand(ivPtr)));
        // B14 【讲解】 连回条件块决定还有没有后续元素。
        insert(createBranchInst(condBB->blockId));

        // B14 【讲解】 切换到所有元素处理完后到达的出口。
        curBlock = endBB;
        // 让结果指针成为当前最大寄存器
        // B16 【讲解】 产生一个零偏移结果地址，供 genExpr 作为最后生成的结果编号返回。
        size_t result = emitElementPtrImme(tmpBase, elem, 0);
        // B16 【讲解】 继续把动态首维登记到最终地址编号上，为后续复制或传参保留长度。
        if (dims.front() < 0) tensorFirstDims[result] = first;
    }

    /* B15 【讲解】
     * B15 设 A 为 [M,N]、B 为 [N,P]。先检查公共维，分配 M*P 项。i 选 A 的行，j 选 B 的列，k 沿公共维累加。
     * B16 M 可来自张量形参的实际首维。N 与 P 是语义阶段保留下来的尾维，右矩阵的实际首维仍需要与 N 核对。
     */
    // B15 【讲解】 矩阵乘接收包含左右操作数的 BinaryExpr，从节点属性取得输入输出形状。
    void ASTCodeGen::emitTensorMatMul(FE::AST::BinaryExpr& node, Module* m)
    {
        // B15 【讲解】 取左矩阵完整 shape，以其尾维作为公共维的候选。
        const auto& ld = node.lhs->attr.val.value.dims;
        // B15 【讲解】 取右矩阵完整 shape，以其尾维作为结果列数。
        const auto& rd = node.rhs->attr.val.value.dims;
        // B15 【讲解】 将输入秩为 2 作为矩阵乘生成器的防御性条件。
        if (ld.size() != 2 || rd.size() != 2) ERROR("MatMul requires 2-D tensors");
        // B16 【讲解】 从输出表达式属性读取语义推导好的形状。
        const auto& dims = node.attr.val.value.dims;
        // B16 【讲解】 N 是左矩阵每行元素数，P 是右矩阵和结果每行元素数。
        int N = ld[1], P = rd[1];
        // B15 【讲解】 从输出表达式类型得到 LLVM 元素类型，选择整数或浮点运算。
        DataType elem = convert(node.attr.val.value.type);
        // B15 【讲解】 生成左矩阵表达式，得到 A 的首元素地址。
        size_t aReg = genExpr(*node.lhs, m);
        // B15 【讲解】 生成右矩阵表达式，得到 B 的首元素地址。
        size_t bReg = genExpr(*node.rhs, m);
        // B16 【讲解】 获取 A 的实际行数 M，结果矩阵沿用这个行数。
        Operand* first = tensorFirstDim(aReg, ld);
        // B16 【讲解】 检查左矩阵列数 N 与右矩阵实际行数相等，保证实际能完成每一格的点积。
        requireSameTensorExtent(getImmeI32Operand(N), tensorFirstDim(bReg, rd));
        // B16 【讲解】 计算结果矩阵的元素数 M*P。
        Operand* total = tensorElementCount(first, dims);
        // B16 【讲解】 为结果申请对应长度的连续内存。
        size_t tmpBase = allocateTensorTemp(elem, total);

        // B15 【讲解】 分配 i 的 i32 槽，控制结果行与 A 的行。
        size_t iPtr = newEntryAlloca(DataType::I32);
        // B15 【讲解】 分配 j 的 i32 槽，控制结果列与 B 的列。
        size_t jPtr = newEntryAlloca(DataType::I32);
        // B15 【讲解】 分配 k 的 i32 槽，沿公共维遍历。
        size_t kPtr = newEntryAlloca(DataType::I32);
        // B15 【讲解】 分配与元素类型一致的累加槽，保存一个结果格当前的部分和。
        size_t sPtr = newEntryAlloca(elem);

        // B15 【讲解】 在矩阵计算开始之前初始化外层下标 i=0。
        insert(createStoreInst(DataType::I32, getImmeI32Operand(0), getRegOperand(iPtr)));
        // B15 【讲解】 创建外层 i<M 的条件块。
        Block* iCond = createBlock();
        // B15 【讲解】 创建处理某一行的入口，行内会启动 j 循环。
        Block* iBody = createBlock();
        // B15 【讲解】 创建所有结果行完成后到达的外层出口。
        Block* iEnd  = createBlock();
        // B15 【讲解】 让矩阵计算从 i 条件开始运行。
        insert(createBranchInst(iCond->blockId));

        // B15 【讲解】 把生成比较的位置切到 iCond。
        curBlock = iCond;
        // B15 【讲解】 给读出的 i 分配结果编号。
        size_t iReg = getNewRegId();
        // B15 【讲解】 取外层行号的当前值。
        insert(createLoadInst(DataType::I32, getRegOperand(iPtr), iReg));
        // B15 【讲解】 为 i<M 的 i1 结果分配编号。
        size_t iCmp = getNewRegId();
        // B16 【讲解】 把当前行号与实际左矩阵行数 M 比较，静态与动态时使用同一比较接口。
        insert(new IcmpInst(DataType::I32, ICmpOp::SLT, getRegOperand(iReg), first, getRegOperand(iCmp)));
        // B15 【讲解】 还有行就进 iBody，处理完所有行才进 iEnd。
        insert(createBranchInst(iCmp, iBody->blockId, iEnd->blockId));

        // B15 【讲解】 在当前行的入口生成对 j 的初始化。
        curBlock = iBody;
        // B15 【讲解】 每一行独立从第 0 列开始。
        insert(createStoreInst(DataType::I32, getImmeI32Operand(0), getRegOperand(jPtr)));
        // B15 【讲解】 创建 j<P 的条件块。
        Block* jCond = createBlock();
        // B15 【讲解】 创建当前结果格 (i,j) 开始计算的位置。
        Block* jBody = createBlock();
        // B15 【讲解】 创建当前行的所有列都完成时到达的出口。
        Block* jEnd  = createBlock();
        // B15 【讲解】 从本行初始化位置转入第一次列条件检查。
        insert(createBranchInst(jCond->blockId));

        // B15 【讲解】 切换到 jCond，开始生成读取列号和比较。
        curBlock = jCond;
        // B15 【讲解】 为当前 j 分配结果编号。
        size_t jReg = getNewRegId();
        // B15 【讲解】 读当前列号，并在该轮 j 的后续块中使用。
        insert(createLoadInst(DataType::I32, getRegOperand(jPtr), jReg));
        // B15 【讲解】 为 j<P 的布尔结果准备编号。
        size_t jCmp = getNewRegId();
        // B15 【讲解】 P 是编译期列宽，所以比较工厂直接用右侧立即数。
        insert(createIcmpInst_ImmeRight(ICmpOp::SLT, jReg, P, jCmp));
        // B15 【讲解】 有列待算则进 jBody，一行做完则进 jEnd。
        insert(createBranchInst(jCmp, jBody->blockId, jEnd->blockId));

        /* B15 【讲解】
         * B15 每个 (i,j) 都要给累加器和 k 置零。k 循环结束以后再写 C[i][j]，因此不同格子的累加值不会串在一起。
         */
        // B15 【讲解】 切到当前格子的开始位置，这里重置此格的累加状态。
        curBlock = jBody;
        // B15 【讲解】 选择与结果元素类型一致的零。
        if (elem == DataType::F32)
            // B15 【讲解】 对 float 元素，把浮点零存入累加槽。
            insert(createStoreInst(elem, getImmeF32Operand(0.0f), getRegOperand(sPtr)));
        else
            // B15 【讲解】 对 i32 元素，写整数零。
            insert(createStoreInst(elem, getImmeI32Operand(0), getRegOperand(sPtr)));

        // B15 【讲解】 同时把公共维下标 k 置零，准备这一个格子的点积。
        insert(createStoreInst(DataType::I32, getImmeI32Operand(0), getRegOperand(kPtr)));
        // B15 【讲解】 创建 k<N 的条件检查块。
        Block* kCond = createBlock();
        // B15 【讲解】 创建一次乘加的位置。
        Block* kBody = createBlock();
        // B15 【讲解】 创建 k 结束后写回当前结果格的位置。
        Block* kEnd  = createBlock();
        // B15 【讲解】 由累加初始化结束处进入第一轮 k 判定。
        insert(createBranchInst(kCond->blockId));

        // B15 【讲解】 将插入点置于 kCond。
        curBlock = kCond;
        // B15 【讲解】 为这轮读取的 k 值分配新编号。
        size_t kReg = getNewRegId();
        // B15 【讲解】 从 kPtr 槽读取公共维下标。
        insert(createLoadInst(DataType::I32, getRegOperand(kPtr), kReg));
        // B15 【讲解】 为 k<N 的比较结果分配编号。
        size_t kCmp = getNewRegId();
        // B15 【讲解】 按编译期已知的 N 决定是否还有公共维成员。
        insert(createIcmpInst_ImmeRight(ICmpOp::SLT, kReg, N, kCmp));
        // B15 【讲解】 真时进入本次乘加，假时写回本格的总和。
        insert(createBranchInst(kCmp, kBody->blockId, kEnd->blockId));

        /* B15 【讲解】
         * B15 行主序下 A[i,k] 在 i*N+k，B[k,j] 在 k*P+j。先乘并加成元素偏移，再用元素类型做 GEP 和 load。
         */
        // B15 【讲解】 切换到 kBody 生成读取 A[i,k] 与 B[k,j] 的代码。
        curBlock = kBody;
        // A[i][k]
        // B15 【讲解】 准备 i*N 的中间结果编号。
        size_t offA = getNewRegId();
        // B15 【讲解】 用已知的 A 每行宽 N 乘以当前行号 i，得到左矩阵当前行起点。
        insert(createArithmeticI32Inst_ImmeLeft(Operator::MUL, N, iReg, offA));
        // B15 【讲解】 为完整左偏移 i*N+k 预留编号。
        size_t offA2 = getNewRegId();
        // B15 【讲解】 在行起点上加 k，确定 A 本轮参与计算的元素。
        insert(createArithmeticI32Inst(Operator::ADD, offA, kReg, offA2));
        // B15 【讲解】 从 A 的基址按该偏移生成元素指针。
        size_t pA = emitElementPtr(aReg, elem, offA2);
        // B15 【讲解】 为 A[i,k] 的值准备 load 结果编号。
        size_t vA = getNewRegId();
        // B15 【讲解】 按相应元素类型读入左矩阵的这一项。
        insert(createLoadInst(elem, getRegOperand(pA), vA));
        // B[k][j]
        // B15 【讲解】 为 B 的行起点 k*P 预留编号。
        size_t offB = getNewRegId();
        // B15 【讲解】 以 B 的列宽 P 乘公共维下标 k，定位 B 的第 k 行。
        insert(createArithmeticI32Inst_ImmeLeft(Operator::MUL, P, kReg, offB));
        // B15 【讲解】 为完整右偏移 k*P+j 预留编号。
        size_t offB2 = getNewRegId();
        // B15 【讲解】 按同一结果列 j 偏移到 B[k,j]。
        insert(createArithmeticI32Inst(Operator::ADD, offB, jReg, offB2));
        // B15 【讲解】 用线性偏移得到 B 对应元素的地址。
        size_t pB = emitElementPtr(bReg, elem, offB2);
        // B15 【讲解】 为读取右元素预留结果编号。
        size_t vB = getNewRegId();
        // B15 【讲解】 将该元素读到 vB。
        insert(createLoadInst(elem, getRegOperand(pB), vB));
        // sum += A * B
        // B15 【讲解】 为本轮乘积准备结果编号。
        size_t prod = getNewRegId();
        // B15 【讲解】 选择 float 的 fmul 或 i32 的 mul，完成点积中的一次乘法。
        insert(new ArithmeticInst(elem == DataType::F32 ? Operator::FMUL : Operator::MUL, elem,
            // B15 【讲解】 两个输入分别是刚刚读出的 vA、vB，目标为 prod。
            getRegOperand(vA), getRegOperand(vB), getRegOperand(prod)));
        // B15 【讲解】 为读取部分和的 load 准备结果编号。
        size_t sum = getNewRegId();
        // B15 【讲解】 从累加槽取上轮留下的和。k=0 时读到当前格初始化的零。
        insert(createLoadInst(elem, getRegOperand(sPtr), sum));
        // B15 【讲解】 为旧和加乘积后的新结果分配编号。
        size_t sum2 = getNewRegId();
        // B15 【讲解】 根据元素类型使用 fadd 或整数 add，避免混用类型。
        insert(new ArithmeticInst(elem == DataType::F32 ? Operator::FADD : Operator::ADD, elem,
            // B15 【讲解】 旧和与当前乘积作为输入，新和由 sum2 接收。
            getRegOperand(sum), getRegOperand(prod), getRegOperand(sum2)));
        // B15 【讲解】 将新部分和写回 sPtr，下一轮 k 再从这里读。
        insert(createStoreInst(elem, sum2, getRegOperand(sPtr)));

        // B15 【讲解】 为递增后的公共维下标准备编号。
        size_t kNext = getNewRegId();
        // B15 【讲解】 计算 k+1。
        insert(createArithmeticI32Inst_ImmeLeft(Operator::ADD, 1, kReg, kNext));
        // B15 【讲解】 将递增值写回 k 槽。
        insert(createStoreInst(DataType::I32, kNext, getRegOperand(kPtr)));
        // B15 【讲解】 连回 kCond，通过更新后的 k 决定继续累加或写回本格。
        insert(createBranchInst(kCond->blockId));

        /* B15 【讲解】
         * B15 k 达到 N 时，槽里保存本格的完整点积。在 kEnd 写 C 的 i*P+j，递增 j 后回到 jCond。
         */
        // B15 【讲解】 k 循环结束，开始生成把点积写到结果矩阵的步骤。
        curBlock = kEnd;
        // C[i][j] = sum
        // B15 【讲解】 为结果行 i 的起点 i*P 预留编号。
        size_t offC = getNewRegId();
        // B15 【讲解】 结果每行 P 项，依当前 i 找到行起始偏移。
        insert(createArithmeticI32Inst_ImmeLeft(Operator::MUL, P, iReg, offC));
        // B15 【讲解】 为完整偏移 i*P+j 预留编号。
        size_t offC2 = getNewRegId();
        // B15 【讲解】 加上当前列 j 得到 C[i,j] 的线性位置。
        insert(createArithmeticI32Inst(Operator::ADD, offC, jReg, offC2));
        // B15 【讲解】 从结果临时区的基址定位这一项。
        size_t pC = emitElementPtr(tmpBase, elem, offC2);
        // B15 【讲解】 为读取最终点积的结果编号留位。
        size_t sumFinal = getNewRegId();
        // B15 【讲解】 从累加槽取出已经完成的总和。
        insert(createLoadInst(elem, getRegOperand(sPtr), sumFinal));
        // B15 【讲解】 把最终点积存入计算好的结果元素地址。
        insert(createStoreInst(elem, sumFinal, getRegOperand(pC)));

        // B15 【讲解】 为下一结果列预留编号。
        size_t jNext = getNewRegId();
        // B15 【讲解】 计算 j+1，准备处理同一行的下一格。
        insert(createArithmeticI32Inst_ImmeLeft(Operator::ADD, 1, jReg, jNext));
        // B15 【讲解】 将新列号写回 j 槽。
        insert(createStoreInst(DataType::I32, jNext, getRegOperand(jPtr)));
        // B15 【讲解】 回到 jCond 检查当前行还有没有待计算的列。
        insert(createBranchInst(jCond->blockId));

        // B15 【讲解】 j 达到 P 进入 jEnd，当前行处理完。
        curBlock = jEnd;
        // B15 【讲解】 为下一行的编号预留结果。
        size_t iNext = getNewRegId();
        // B15 【讲解】 计算 i+1。
        insert(createArithmeticI32Inst_ImmeLeft(Operator::ADD, 1, iReg, iNext));
        // B15 【讲解】 更新外层行号。
        insert(createStoreInst(DataType::I32, iNext, getRegOperand(iPtr)));
        // B15 【讲解】 回 iCond 决定是否开启新行。新行会重置 j。
        insert(createBranchInst(iCond->blockId));

        // B15 【讲解】 i 达到 M 时矩阵乘结束，选择 iEnd 作为插入点。
        curBlock = iEnd;
        // B16 【讲解】 发零偏移 GEP，保证交出去的最后结果编号对应矩阵基址。
        size_t result = emitElementPtrImme(tmpBase, elem, 0);
        // B16 【讲解】 输出形状首维动态时，将 M 关联到该地址供下游读取。
        if (dims.front() < 0) tensorFirstDims[result] = first;
    }

    /* B14 【讲解】
     * B14 单元素 GEP 以标量类型为源类型，空 dims 表示连续元素区。偏移单位是元素，结果是地址。
     */
    // B14 【讲解】 此重载接收运行时偏移的编号，elem 决定 GEP 每步的元素大小。
    size_t ASTCodeGen::emitElementPtr(size_t baseReg, DataType elem, size_t offsetReg)
    {
        // B14 【讲解】 为新地址分配编号。
        size_t result = getNewRegId();
        // B14 【讲解】 基址与下标都来自寄存器，空 dims 直接以 elem 为 GEP 源类型。
        insert(createGEP_I32Inst(elem, getRegOperand(baseReg), {}, {getRegOperand(offsetReg)}, result));
        // B14 【讲解】 返回 GEP 定义的地址编号，调用者据此生成 load 或 store。
        return result;
    }

    // B14 【讲解】 立即数版本的 offset 已是 C++ 整数，常用于结果基址的零偏移。
    size_t ASTCodeGen::emitElementPtrImme(size_t baseReg, DataType elem, int offset)
    {
        // B14 【讲解】 新建一个地址结果编号，保证外层能从 genExpr 取到它。
        size_t result = getNewRegId();
        // B14 【讲解】 将偏移包装成 i32 立即数。offset 为 0 时数值地址与原基址相同。
        insert(createGEP_I32Inst(elem, getRegOperand(baseReg), {}, {getImmeI32Operand(offset)}, result));
        // B14 【讲解】 交出新定义的地址编号。
        return result;
    }

// B14 【讲解】 与文件开头的 ME 命名空间对应。
}  // namespace ME
