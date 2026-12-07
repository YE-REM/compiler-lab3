#include <middleend/visitor/codegen/ast_codegen.h>
// B07 【讲解】 为长加法链把收集结果倒序使用 std::reverse。
#include <algorithm>

namespace ME
{
    void ASTCodeGen::visit(FE::AST::LeftValExpr& node, Module* m)
    {
        // TODO(Lab 3-2): 生成左值表达式的取址/取值 IR
        // 查找变量位置（全局或局部），处理数组下标/GEP，必要时发出load
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement LeftValExpr IR generation");

        /* B07 【讲解】
         * B07 数组左值的 address 可能是局部槽、全局对象或 GEP 的结果。getLValueAddress 取址，下面再根据表达式属性决定是否读取。
         * B09 a[1] 保留一行，f(a[1]) 可使用这一行的地址。a[1][2] 已定位一个元素，走 load。
         */
        // B07 【讲解】 先得到左值对应的地址操作数。对于聚合，取址过程中会计算下标并定义 GEP 结果。
        Operand* address = getLValueAddress(node, m);

        // B09 【讲解】 读取表达式本身经过下标之后的属性。相同的声明名可以得到不同的剩余形状。
        const auto& value = node.attr.val.value;
        // 数组或张量表达式保留地址。只有元素和普通标量需要 load。
        // B09 【讲解】 仍有数组或张量形状时保留地址，结束左值访问。
        if (value.isArray || value.isTensor) return;

        // B07 【讲解】 需要读标量时为 load 留出新的结果编号。
        size_t valueReg = getNewRegId();
        // B07 【讲解】 从地址读取前端类型对应的 LLVM 标量，把指令写到当前块。
        insert(createLoadInst(convert(node.attr.val.value.type), address, valueReg));
    }

    void ASTCodeGen::visit(FE::AST::LiteralExpr& node, Module* m)
    {
        (void)m;

        // B07 【讲解】 框架已有的 LiteralExpr 用加零指令给字面量定义寄存器结果，满足 genExpr 的结果约定。
        size_t reg = getNewRegId();
        switch (node.literal.type->getBaseType())
        {
            case FE::AST::Type_t::INT:
            case FE::AST::Type_t::LL:  // treat as I32
            {
                int             val  = node.literal.getInt();
                ArithmeticInst* inst = createArithmeticI32Inst_ImmeAll(Operator::ADD, val, 0, reg);  // reg = val + 0
                insert(inst);
                break;
            }
            case FE::AST::Type_t::FLOAT:
            {
                float           val  = node.literal.getFloat();
                ArithmeticInst* inst = createArithmeticF32Inst_ImmeAll(Operator::FADD, val, 0, reg);  // reg = val + 0
                insert(inst);
                break;
            }
            default: ERROR("Unsupported literal type");
        }
    }

    void ASTCodeGen::visit(FE::AST::UnaryExpr& node, Module* m)
    {
        // TODO(Lab 3-2): 生成一元运算的 IR（访问操作数、必要的类型转换、发出运算指令）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement UnaryExpr IR generation");

        // B07 【讲解】 子表达式不存在时无需发出一元运算指令。
        if (!node.expr) return;
        // B14 【讲解】 检查语义结果是否仍是张量，决定逐元素或普通标量路径。
        if (node.attr.val.value.isTensor)
        {
            // B14 【讲解】 调用张量一元访问辅助，生成元素循环和临时结果地址。
            emitTensorUnary(node, m);
            // B14 【讲解】 张量一元生成完成，结束访问。
            return;
        }
        // B07 【讲解】 标量路径按 AST 运算符交给 handleUnaryCalc，它负责求值、类型处理和选择 opcode。
        handleUnaryCalc(*node.expr, node.op, m);
    }

    void ASTCodeGen::handleAssign(FE::AST::LeftValExpr& lhs, FE::AST::ExprNode& rhs, Module* m)
    {
        // TODO(Lab 3-2): 生成赋值语句的 IR（计算右值、类型转换、store 到左值地址）
        // (void)lhs;
        // (void)rhs;
        // (void)m;
        // TODO("Lab3-2: Implement assignment IR generation");

        /* B07 【讲解】
         * B07 赋值左侧先取地址，右侧再生成一次。标量转成左值类型后写入，B14 的张量路径改用逐项复制。
         * B16 动态首维随结果地址转移。像 b = (a = c) 这样的外层使用可以从内层赋值结果恢复长度。
         */
        // B07 【讲解】 获取允许写入的左值地址。带下标的左值此时已经走过对应的 GEP。
        Operand* address = getLValueAddress(lhs, m);
        // B07 【讲解】 取左值剩余表达式的类型。在张量分支中它提供元素的读写类型。
        const auto type = convert(lhs.attr.val.value.type);
        // B07 【讲解】 生成右表达式的值或地址，子表达式可能改变当前块。
        size_t value = genExpr(rhs, m);
        // B14 【讲解】 真正具备整体张量形状的赋值走聚合复制路径。
        if (lhs.attr.val.value.isTensor)
        {
            // B14 【讲解】 取目标的剩余 shape，应与赋值前端接受的源形状兼容。
            const auto& dims = lhs.attr.val.value.dims;
            // B16 【讲解】 用目标地址和源结果地址构造复制循环，分别传两侧的 shape 用于恢复长度。
            emitTensorAssign(address->getRegNum(), value, type, dims, rhs.attr.val.value.dims);

            // 赋值表达式的值是目标张量，元素复制结束后重新产生其地址。
            // B14 【讲解】 复制循环自身使用多个寄存器，需要为赋值表达式的目标地址重新产生一个结果编号。
            size_t result = getNewRegId();
            // B14 【讲解】 基于已有地址生成零偏移 GEP，地址保持相同，最后定义的寄存器重新成为表达式结果。
            insert(createGEP_I32Inst(type, address, {}, {getImmeI32Operand(0)}, result));
            // B16 【讲解】 若静态形状以负数标记动态首维，给新地址编号补上同一个长度操作数。
            if (dims.front() < 0) tensorFirstDims[result] = tensorFirstDim(address->getRegNum(), dims);
            // B14 【讲解】 聚合路径已复制完成，直接结束赋值生成。
            return;
        }

        // B07 【讲解】 把标量右值转换成左值类型，后续用该类型写内存。
        value = castReg(value, convert(rhs.attr.val.value.type), type);
        // B07 【讲解】 在求值后的当前块生成 store。本行使用步骤 74 计算出的目标地址。
        insert(createStoreInst(type, value, address));
    }

    /* B08 【讲解】
     * B08 值位置的 && 需要一个汇合后可读的 i1。左侧假直接写 0，左侧真才执行右侧。
     */
    // B08 【讲解】 进入短路 AND 的值生成流程。
    void ASTCodeGen::handleLogicalAnd(
        // B08 【讲解】 参数含原表达式节点、左右操作数及同一个 Module*，当前算法读取左右子树。
        FE::AST::BinaryExpr& node, FE::AST::ExprNode& lhs, FE::AST::ExprNode& rhs, Module* m)
    {
        // TODO(Lab 3-2): 生成短路与的基本块与条件分支
        // (void)node;
        // (void)lhs;
        // (void)rhs;
        // (void)m;
        // TODO("Lab3-2: Implement logical AND codegen");

        // B08 【讲解】 node 没有被直接使用，保留接口以便二元表达式访问器统一调用。
        (void)node;
        // B08 【讲解】 在入口分配一个 i1 存储槽，真路径与假路径都能写入。
        size_t tmpPtr = newEntryAlloca(DataType::I1);
        // B08 【讲解】 只先求左操作数，并转成供 br 使用的 i1。
        size_t lhsReg = genBool(lhs, m);
        // B08 【讲解】 建立真正计算右操作数的块。
        Block* rhsBB  = createBlock();
        // B08 【讲解】 建立短路为假的路径，左边假时运行时进入这里。
        Block* falseBB = createBlock();
        // B08 【讲解】 建立两条路径的公共汇合块。
        Block* endBB  = createBlock();

        // B08 【讲解】 左边真才进入 rhsBB，左边假直接到 falseBB。
        insert(createBranchInst(lhsReg, rhsBB->blockId, falseBB->blockId));
        // B08 【讲解】 从短路为假的块开始写指令。
        enterBlock(falseBB);
        // B08 【讲解】 它的结果已确定为 false，向公共槽写 i1 0。
        insert(createStoreInst(DataType::I1, getImmeI32Operand(0), getRegOperand(tmpPtr)));
        // B08 【讲解】 假路径写完结果以后直接连汇合。
        insert(createBranchInst(endBB->blockId));

        // B08 【讲解】 从 RHS 块开始生成右子树。
        enterBlock(rhsBB);
        // B08 【讲解】 生成右侧表达式及布尔化指令。内部有短路时，求值可能结束在它自己的汇合块。
        size_t rhsReg = genBool(rhs, m);
        // B08 【讲解】 将实际求得的右侧真值存到公共槽。
        insert(createStoreInst(DataType::I1, rhsReg, getRegOperand(tmpPtr)));
        // B08 【讲解】 从右侧求值完成的块跳到共同出口。
        insert(createBranchInst(endBB->blockId));

        // B08 【讲解】 将后续插入点切到端点。两条运行时前驱均已定义公共槽内容。
        enterBlock(endBB);
        // B08 【讲解】 给汇合处读出的 i1 准备结果编号。
        size_t res   = getNewRegId();
        // B08 【讲解】 这条 load 成为整个 && 表达式的结果。
        insert(createLoadInst(DataType::I1, getRegOperand(tmpPtr), res));
    }

    /* B08 【讲解】
     * B08 值位置的 || 对称地在左侧真时写 1，左侧假才计算右侧。
     */
    // B08 【讲解】 进入短路 OR 的值生成流程。
    void ASTCodeGen::handleLogicalOr(
        // B08 【讲解】 该接口接收当前表达式与其左右子树，复用语句执行中的 Module。
        FE::AST::BinaryExpr& node, FE::AST::ExprNode& lhs, FE::AST::ExprNode& rhs, Module* m)
    {
        // TODO(Lab 3-2): 生成短路或的基本块与条件分支
        // (void)node;
        // (void)lhs;
        // (void)rhs;
        // (void)m;
        // TODO("Lab3-2: Implement logical OR codegen");

        // B08 【讲解】 原节点保留在接口中，实际按左右子节点构造。
        (void)node;
        // B08 【讲解】 分配两条分支可共享的 i1 存储槽。
        size_t tmpPtr  = newEntryAlloca(DataType::I1);
        // B08 【讲解】 先求左侧真值，结束时以最新 curBlock 为分支发出位置。
        size_t lhsReg  = genBool(lhs, m);
        // B08 【讲解】 左侧真时短路到 trueBB。
        Block* trueBB  = createBlock();
        // B08 【讲解】 左侧假时到 rhsBB，继续求右侧。
        Block* rhsBB   = createBlock();
        // B08 【讲解】 预留两条路径共同读取结果的位置。
        Block* endBB   = createBlock();

        // B08 【讲解】 发条件跳转。真直接到 true，假需要执行右侧。
        insert(createBranchInst(lhsReg, trueBB->blockId, rhsBB->blockId));
        // B08 【讲解】 开始生成短路为真的路径。
        enterBlock(trueBB);
        // B08 【讲解】 将 i1 1 写入公共槽，确定这一条路径的表达式值。
        insert(createStoreInst(DataType::I1, getImmeI32Operand(1), getRegOperand(tmpPtr)));
        // B08 【讲解】 从真路径跳到汇合。
        insert(createBranchInst(endBB->blockId));

        // B08 【讲解】 从 rhsBB 开始生成右侧。
        enterBlock(rhsBB);
        // B08 【讲解】 右操作数的 AST 在这里才被生成并转成 i1，运行时仅在左侧假时执行。
        size_t rhsReg = genBool(rhs, m);
        // B08 【讲解】 写入实际的右侧布尔结果。
        insert(createStoreInst(DataType::I1, rhsReg, getRegOperand(tmpPtr)));
        // B08 【讲解】 从右侧的实际尾块连到汇合。
        insert(createBranchInst(endBB->blockId));

        // B08 【讲解】 把插入点移到公共出口，此处后接外层表达式或语句。
        enterBlock(endBB);
        // B08 【讲解】 预留一项 i1 结果编号。
        size_t res = getNewRegId();
        // B08 【讲解】 load 公共槽，提供整个 || 的值。
        insert(createLoadInst(DataType::I1, getRegOperand(tmpPtr), res));
    }

    void ASTCodeGen::visit(FE::AST::BinaryExpr& node, Module* m)
    {
        // TODO(Lab 3-2): 生成二元表达式 IR（含赋值、逻辑与/或、算术/比较）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement BinaryExpr IR generation");

        // B07 【讲解】 任一操作数为空都无法构造完整二元运算，提前结束访问。
        if (!node.lhs || !node.rhs) return;

        // B07 【讲解】 按 AST 运算符识别赋值。此时左侧需要取址，而普通运算需要求值。
        if (node.op == FE::AST::Operator::ASSIGN)
        {
            // B07 【讲解】 将左侧转作 LeftValExpr，才能读取 Entry 和下标并定位写入位置。
            auto* lhs = dynamic_cast<FE::AST::LeftValExpr*>(node.lhs);
            // B07 【讲解】 这个检查保护中端内部约定。通过语义阶段后应已有合法的赋值左侧。
            if (!lhs) ERROR("Assignment lhs is not a left-value expression");
            // B07 【讲解】 委托给赋值辅助处理取址、右侧求值和最终写入。
            handleAssign(*lhs, *node.rhs, m);
            // B07 【讲解】 赋值生成完成，不再执行其他二元分支。
            return;
        }

        // B08 【讲解】 按语法树运算符识别短路与。
        if (node.op == FE::AST::Operator::AND)
        {
            // B08 【讲解】 需要一个可用的表达式值时交给 handleLogicalAnd。
            handleLogicalAnd(node, *node.lhs, *node.rhs, m);
            // B08 【讲解】 AND 路径已设置整个表达式的结果。
            return;
        }
        // B08 【讲解】 同理按运算符识别短路或。
        if (node.op == FE::AST::Operator::OR)
        {
            // B08 【讲解】 调用专门的值生成路径，左侧为真时运行时不会求右侧。
            handleLogicalOr(node, *node.lhs, *node.rhs, m);
            // B08 【讲解】 OR 路径已设置结果。
            return;
        }
        // B15 【讲解】 专门检查矩阵乘 @，放在普通张量二元路径之前。
        if (node.op == FE::AST::Operator::MATMUL)
        {
            // B15 【讲解】 让矩阵乘辅助生成行、列和公共维三层循环。
            emitTensorMatMul(node, m);
            // B15 【讲解】 矩阵乘返回结果地址后，结束本次访问。
            return;
        }

        // B14 【讲解】 任一操作数保留张量形状时，按已经检查的逐元素算术规则处理。
        if (node.lhs->attr.val.value.isTensor || node.rhs->attr.val.value.isTensor)
        {
            // B14 【讲解】 让张量辅助读取左右操作数并生成对应的元素循环。
            emitTensorElementwise(node, m);
            // B14 【讲解】 逐元素路径已留下结果地址。
            return;
        }

        /* B07 【讲解】
         * B07 左结合的长表达式形状类似 ((a+b)+c)+d。先沿左孩子收集 d、c、b、a，再反转，按 a、b、c、d 的顺序迭代并做逐次类型提升。
         */
        // 长加法链的迭代生成，避免左深 AST 造成递归爆栈。
        // B07 【讲解】 优化对象为标量 ADD。数组和张量有独立的值与地址约定。
        if (node.op == FE::AST::Operator::ADD && !node.attr.val.value.isTensor && !node.attr.val.value.isArray)
        {
            // B07 【讲解】 建立子表达式指针列表，只记录已有 AST 节点供后续遍历。
            std::vector<FE::AST::ExprNode*> operands;
            // B07 【讲解】 从当前这棵 BinaryExpr 开始沿左侧下探。
            FE::AST::ExprNode*              cur = &node;
            // B07 【讲解】 子树仍是 BinaryExpr 时，才可能继续拆分加法链。
            while (auto* b = dynamic_cast<FE::AST::BinaryExpr*>(cur))
            {
                // B07 【讲解】 遇到其他二元运算或缺少孩子就停止，把剩余子树当作一个整体求值。
                if (b->op != FE::AST::Operator::ADD || !b->lhs || !b->rhs) break;
                // B07 【讲解】 保存当前加法节点的右孩子，最先存入的是最外层的右操作数。
                operands.push_back(b->rhs);
                // B07 【讲解】 将游标移到该节点的左孩子，继续拆左深结构。
                cur = b->lhs;
            }
            // B07 【讲解】 超过一个 ADD 节点才使用迭代构造路径。
            if (operands.size() > 1)
            {
                // B07 【讲解】 把停止处的左端表达式也放进去，保证每个操作数都参与。
                operands.push_back(cur);
                // B07 【讲解】 反转从树外到树内的收集顺序，回到原左结合求值次序。
                std::reverse(operands.begin(), operands.end());

                // B07 【讲解】 生成链首表达式，作为初始累计值。
                size_t   accReg  = genExpr(*operands[0], m);
                // B07 【讲解】 同时保存累计值的 LLVM 类型，以便下一次按两侧提升。
                DataType accType = convert(operands[0]->attr.val.value.type);
                // B07 【讲解】 从第二个操作数开始，逐项与当前累计值相加。
                for (size_t i = 1; i < operands.size(); ++i)
                {
                    // B07 【讲解】 当前右操作数可包含计算或调用，由 genExpr 在此处求一次。
                    size_t   rhsReg  = genExpr(*operands[i], m);
                    // B07 【讲解】 读取右操作数经过语义检查的类型。
                    DataType rhsType = convert(operands[i]->attr.val.value.type);
                    // B07 【讲解】 任一侧为浮点时以 float 加法合并。
                    DataType pType   = (accType == DataType::F32 || rhsType == DataType::F32) ? DataType::F32
                                                                                              // B07 【讲解】 其余标量统一用 i32，布尔值需要时也会拓宽。
                                                                                              : DataType::I32;
                    // B07 【讲解】 将上一轮的累计值按本轮共同类型转换。
                    accReg = castReg(accReg, accType, pType);
                    // B07 【讲解】 将本轮右操作数也转为同一 LLVM 类型。
                    rhsReg = castReg(rhsReg, rhsType, pType);
                    // B07 【讲解】 为本轮的加法结果预留独立编号。
                    size_t res = getNewRegId();
                    // B07 【讲解】 选择 FADD 或 ADD，把运算落到右侧求值后的当前块。
                    insert(new ArithmeticInst(pType == DataType::F32 ? Operator::FADD : Operator::ADD, pType,
                        // B07 【讲解】 两个已类型对齐的寄存器是输入，res 是本轮新定义的结果。
                        getRegOperand(accReg), getRegOperand(rhsReg), getRegOperand(res)));
                    // B07 【讲解】 将结果编号作为下一轮的左操作数。
                    accReg  = res;
                    // B07 【讲解】 记住累计值现在用共同类型表示。
                    accType = pType;
                }
                // B07 【讲解】 迭代已完成整条链，最后产生的寄存器就是整个表达式的结果。
                return;
            }
        }

        // B07 【讲解】 普通标量二元运算交给 handleBinaryCalc，使用它的提升规则和 opcode 表。
        handleBinaryCalc(*node.lhs, *node.rhs, node.op, m);
    }

    void ASTCodeGen::visit(FE::AST::CallExpr& node, Module* m)
    {
        // TODO(Lab 3-2): 生成函数调用 IR（准备参数、可选返回寄存器、发出call）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement CallExpr IR generation");

        /* B07 【讲解】
         * B07 实参 AST 按下标与形参 AST 配对。标量要按形参转值，数组和张量使用地址。
         * B16 每个张量地址后跟它的实际首维。固定形状返回的额外目标指针插在整个参数表最前，匹配函数定义的 argRegs。
         */
        // B07 【讲解】 用调用节点的函数 Entry 查到已登记的声明和完整签名。
        const auto& f = *funcDecls.at(node.func);
        // B07 【讲解】 构造本次调用的有序 LLVM 参数表。
        CallInst::argList args;
        // B07 【讲解】 有实参时按 AST 的列表顺序逐项生成。参数数量此前已检查。
        for (size_t i = 0; node.args && i < node.args->size(); ++i)
        {
            // B07 【讲解】 取当前实参表达式节点作为实际值或地址来源。
            auto& expr = *(*node.args)[i];
            // B07 【讲解】 取同一位置的形参声明，决定传参类型。
            const auto& param = *(*f.params)[i];
            // B07 【讲解】 按地址传的形参用 ptr，标量形参使用其声明的 LLVM 类型。
            const auto type = param.varAttr.isPointer ? DataType::PTR : convert(param.type);
            // B07 【讲解】 生成实参。数组或张量访问留下的是 GEP 地址，标量留下的是值。
            size_t reg = genExpr(expr, m);
            // B07 【讲解】 ptr 实参直接使用地址。标量对照形参要求完成转型。
            if (type != DataType::PTR) reg = castReg(reg, convert(expr.attr.val.value.type), type);
            // B07 【讲解】 加入声明类型和实际操作数。该 pair 决定打印时的一个参数项。
            args.emplace_back(type, getRegOperand(reg));
            // B16 【讲解】 对张量形参补一项运行时长度。
            if (param.varAttr.isTensor)
                // B16 【讲解】 从实参地址及其剩余形状取首维，紧接对应 ptr 传 i32。
                args.emplace_back(DataType::I32, tensorFirstDim(reg, expr.attr.val.value.dims));
        }

        // B16 【讲解】 固定形状张量返回有一条单独的调用约定。
        if (f.retDimsKnown)
        {
            // 固定形状返回：调用者分配结果存储，把地址插在参数表最前面。
            // B16 【讲解】 从张量返回类型取具体元素类型，避免把整体张量当作标量打印。
            const auto elem = convert(static_cast<FE::AST::TensorType*>(f.retType)->elem);
            // B16 【讲解】 用已知返回维度在入口分配一个调用方拥有的结果对象。
            size_t storage = newEntryAlloca(elem, f.retDims);
            // B16 【讲解】 为下一条首元素 GEP 的结果预留编号。
            size_t result = getNewRegId();
            // B16 【讲解】 以 rank+1 个零下标从整个聚合走到第一个元素。
            std::vector<Operand*> zeros(f.retDims.size() + 1, getImmeI32Operand(0));
            // B16 【讲解】 在调用处构造该目标地址，使后面的 call 能接收 ptr。
            insert(createGEP_I32Inst(elem, getRegOperand(storage), f.retDims, zeros, result));
            // B16 【讲解】 将结果缓冲地址前置到完整参数表，对应被调用函数的首个形参。
            args.insert(args.begin(), {DataType::PTR, getRegOperand(result)});
            // B16 【讲解】 调用方使用 void 调用。被调用方通过该 ptr 写入结果。
            insert(createCallInst(DataType::VOID, f.entry->getName(), args));
            // B16 【讲解】 生成完成时，最新编号仍是结果地址，外层表达式可用它。
            return;
        }

        // B07 【讲解】 普通返回使用签名给出的 LLVM 标量或 void 类型。
        const auto ret = convert(f.retType);
        // B07 【讲解】 按返回类型选择有无结果的 call 表示。
        if (ret == DataType::VOID)
            // B07 【讲解】 void 路径直接插入调用指令，供需要其副作用的语句使用。
            insert(createCallInst(ret, f.entry->getName(), args));
        else
            // B07 【讲解】 非 void 路径分配结果编号，调用指令定义这个值。
            insert(createCallInst(ret, f.entry->getName(), args, getNewRegId()));
    }

    void ASTCodeGen::visit(FE::AST::CommaExpr& node, Module* m)
    {
        // TODO(Lab 3-2): 依序生成逗号表达式每个子表达式的 IR
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement CommaExpr IR generation");

        // B07 【讲解】 没有子表达式列表时结束访问。
        if (!node.exprs) return;
        // B07 【讲解】 按逗号表达式保存的原始子节点顺序遍历。
        for (FE::AST::ExprNode* e : *node.exprs)
        {
            // B07 【讲解】 每个存在的子表达式完整求值，副作用按顺序生成。最后一个产生的结果按寄存器约定交回上层。
            if (e) genExpr(*e, m);
        }
    }

    /* B07 【讲解】
     * B07 取址用的是对象声明的完整形状，visit(LeftValExpr&) 决定是否 load 时再看表达式索引后的剩余形状。
     * B09 例如 a[2][3] 的 a[1][2] 用源类型 [2 x [3 x i32]] 和下标 0,1,2。形参 p[][3] 的 p[1][2] 用 [3 x i32] 和下标 1,2。
     */
    // B07 【讲解】 入口接收一个左值 AST，返回供 load、store 或地址传递使用的操作数。
    Operand* ASTCodeGen::getLValueAddress(FE::AST::LeftValExpr& node, Module* m)
    {
        // B07 【讲解】 准备用同一个 attr 指针接局部或全局的声明属性。
        const FE::AST::VarAttr* attr;
        // B07 【讲解】 base 最终保存对象的基址，可以是全局符号或寄存器。
        Operand* base;
        // B07 【讲解】 先在局部作用域链按 node.entry 查找。
        size_t local = name2reg.getReg(node.entry);
        // B07 【讲解】 getReg 返回这一特殊值时，局部表没有该名字。
        if (local == static_cast<size_t>(-1))
        {
            // B07 【讲解】 从语义提供的全局表得到声明类型、形状与参数标志。
            attr = &glbSymbols.at(node.entry);
            // B07 【讲解】 全局对象用带名字的全局操作数做基址。
            base = getGlobalOperand(node.entry->getName());
        }
        else
        {
            // B07 【讲解】 按局部地址编号查对象的原始声明属性。
            attr = &reg2attr.at(local);
            // B07 【讲解】 局部地址本身用寄存器操作数表达。
            base = getRegOperand(local);
        }
        // B07 【讲解】 标量对象没有聚合下标层，直接返回已登记的基址。
        if (attr->arrayDims.empty()) return base;

        // B07 【讲解】 复制一份原始形状，允许按参数约定调整 GEP 源类型。
        auto gepDims = attr->arrayDims;
        // B07 【讲解】 单独构造索引操作数列表。源类型和实际索引是 GEP 的两类输入。
        std::vector<Operand*> indices;
        // 数组对象先跨过外层指针。形参指向第一项，GEP 直接使用尾维。
        // B07 【讲解】 指针参数传进来的地址已经指向第一项，按参数表示调整源聚合类型。
        if (attr->isPointer)
            // B07 【讲解】 去掉形参省略的外层维度，余下已知尾维用于计算跨行步长。
            gepDims.erase(gepDims.begin());
        else
            // B07 【讲解】 局部和全局数组对象先用 0 索引当前整个聚合。
            indices.push_back(getImmeI32Operand(0));

        // B07 【讲解】 used 记录源码实际提供了多少个下标，决定是否还保留形状。
        const size_t used = node.indices ? node.indices->size() : 0;
        // B07 【讲解】 有下标表达式时，按写出的顺序走过它们。
        if (node.indices)
        {
            // B07 【讲解】 每个下标本身是 AST 表达式，可能包含算术或调用。
            for (auto* subscript : *node.indices)
            {
                // B07 【讲解】 将实际下标求值后转成 i32，为统一的 GEP 接口准备类型。
                size_t reg = castReg(genExpr(*subscript, m), convert(subscript->attr.val.value.type), DataType::I32);
                // B07 【讲解】 将这个动态索引作为寄存器操作数追加到索引列表。
                indices.push_back(getRegOperand(reg));
            }
        }
        // 少下标一次时保留子数组的首项地址，供参数传递。
        // B07 【讲解】 下标不足时再向下一层取第 0 项，保留所选子对象的起始地址。
        if (used < attr->arrayDims.size()) indices.push_back(getImmeI32Operand(0));

        // B07 【讲解】 分配一个编号，由 GEP 定义最终地址。
        size_t result = getNewRegId();
        // B07 【讲解】 以元素的 LLVM 类型、本次源形状、基址和索引构造指针，不读取内存。
        insert(createGEP_I32Inst(convert(attr->type), base, gepDims, indices, result));
        // B16 【讲解】 对原样使用的动态张量形参，派生地址仍代表同一个完整张量。
        if (attr->isTensor && attr->isPointer && used == 0)
            // B16 【讲解】 把传入地址对应的实际首维登记到 GEP 返回的新编号。
            tensorFirstDims[result] = tensorFirstDims.at(local);
        // B07 【讲解】 将最终的地址编号包装成 Operand*，返回给调用者。
        return getRegOperand(result);
    }


    // B08 【讲解】 该接口从 AST 节点得到一个 i1 值，供逻辑分支和条件跳转使用。
    size_t ASTCodeGen::genBool(FE::AST::ExprNode& expr, Module* m)
    {
        // B08 【讲解】 先 genExpr，再按语义类型调用 castReg。已有 i1 会原样返回。
        return castReg(genExpr(expr, m), convert(expr.attr.val.value.type), DataType::I1);
    }

    /* B08 【讲解】
     * B08 条件位置的逻辑表达式把两个目标向下递归。完整的表达式作为值出现时，才需要前面的保存 i1 并汇合读取的流程。
     */
    // B08 【讲解】 传两个目的块标签，由当前节点生成到这些目的地的分支。
    void ASTCodeGen::emitCond(FE::AST::ExprNode& node, size_t trueTarget, size_t falseTarget, Module* m)
    {
        // B08 【讲解】 在这个函数内用前端 Operator 区分 AST 的 AND 与 OR。
        using FE::AST::Operator;
        // B08 【讲解】 尝试把当前条件识别为二元 AST。
        auto* binary = dynamic_cast<FE::AST::BinaryExpr*>(&node);
        // B08 【讲解】 对短路逻辑生成递归分支，其他操作退到普通求值。
        if (binary && (binary->op == Operator::AND || binary->op == Operator::OR))
        {
            // 条件位置直接传递真、假出口。只有需要右操作数的路径才进入 rhsBB。
            // B08 【讲解】 建立计算右侧的块，何时进入由左侧的条件跳转决定。
            Block* rhsBB = createBlock();
            // B08 【讲解】 AND 只在左侧真时需要右边。
            if (binary->op == Operator::AND)
                // B08 【讲解】 左侧真连右侧块，假直接沿外层的 falseTarget 出去。
                emitCond(*binary->lhs, rhsBB->blockId, falseTarget, m);
            else
                // B08 【讲解】 OR 左侧真直接沿外层的 trueTarget 出去，假才连右侧块。
                emitCond(*binary->lhs, trueTarget, rhsBB->blockId, m);

            // B08 【讲解】 改变编译器的插入点，把右操作数生成在该块。
            enterBlock(rhsBB);
            // B08 【讲解】 右侧使用最初的真假目标，决定整个逻辑表达式的最终方向。
            emitCond(*binary->rhs, trueTarget, falseTarget, m);
            // B08 【讲解】 两侧已完成分支生成，结束此节点。
            return;
        }
        // B08 【讲解】 普通条件先求值并转换为 i1。
        size_t cond = genBool(node, m);
        // B08 【讲解】 将 i1 和两个块标签交给条件 br，追加到求值完成的当前块。
        insert(createBranchInst(cond, trueTarget, falseTarget));
    }

}  // namespace ME
