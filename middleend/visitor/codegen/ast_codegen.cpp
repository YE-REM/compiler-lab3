#include <middleend/visitor/codegen/ast_codegen.h>
#include <debug.h>

namespace ME
{
    void ASTCodeGen::libFuncRegister(Module* m)
    {
        // B07 【讲解】 框架接口。引用 m->funcDecls，登记的每个 FuncDeclInst 会成为文本里的 declare。
        auto& decls = m->funcDecls;

        // int getint();
        decls.emplace_back(new FuncDeclInst(DataType::I32, "getint"));

        // int getch();
        decls.emplace_back(new FuncDeclInst(DataType::I32, "getch"));

        // int getarray(int a[]);
        decls.emplace_back(new FuncDeclInst(DataType::I32, "getarray", {DataType::PTR}));

        // float getfloat();
        decls.emplace_back(new FuncDeclInst(DataType::F32, "getfloat"));

        // int getfarray(float a[]);
        decls.emplace_back(new FuncDeclInst(DataType::I32, "getfarray", {DataType::PTR}));

        // void putint(int a);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "putint", {DataType::I32}));

        // void putch(int a);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "putch", {DataType::I32}));

        // void putarray(int n, int a[]);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "putarray", {DataType::I32, DataType::PTR}));

        // void putfloat(float a);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "putfloat", {DataType::F32}));

        // void putfarray(int n, float a[]);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "putfarray", {DataType::I32, DataType::PTR}));

        // void starttime(int lineno);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "_sysy_starttime", {DataType::I32}));

        // void stoptime(int lineno);
        decls.emplace_back(new FuncDeclInst(DataType::VOID, "_sysy_stoptime", {DataType::I32}));

        // llvm memset
        // B11 【讲解】 框架原型。局部列表初始化生成 call 时沿用这组 ptr、i8、i32、i1 形参。
        decls.emplace_back(new FuncDeclInst(
            DataType::VOID, "llvm.memset.p0.i32", {DataType::PTR, DataType::I8, DataType::I32, DataType::I1}));
    }

    /* B07 【讲解】
     * B07 这条路径用于全局定义。A 已经检查并求出初值，中端按声明器逐项建立 LLVM 对象。
     * B07 追踪 int g=4, h[2]={1}; 时，g 使用标量立即数，h 使用带形状的 VarAttr。两项都进入同一个 m->globalVars。
     */
    void ASTCodeGen::handleGlobalVarDecl(FE::AST::VarDeclStmt* decls, Module* m)
    {
        // TODO(Lab 3-2): 生成全局变量声明 IR（支持标量与数组的初值）
        // (void)decls;
        // (void)m;
        // TODO("Lab3-2: Implement global var declaration IR generation");
        // 全局初值由语义检查折叠，标量取 constValue，数组取展平后的属性。
        // B07 【讲解】 一个 VarDeclStmt 下的 VarDeclaration 可含多个 VarDeclarator。分别完成每个名字的定义。
        for (auto* decl : *decls->decl->decls)
        {
            // B07 【讲解】 按声明 AST 的约定，lval 存的是带名字 Entry 的 LeftValExpr。声明位置本身不用运行一次取值。
            auto* lval = static_cast<FE::AST::LeftValExpr*>(decl->lval);
            // B07 【讲解】 以同一个 Entry 查语义检查器提供的全局属性。at 由前端已成功登记这一前置条件保证。
            const auto& attr = glbSymbols.at(lval->entry);
            // B07 【讲解】 将语义类型转换成 LLVM 标量或元素类型。聚合层次由 arrayDims 另外提供。
            const auto type = convert(attr.type);
            // B07 【讲解】 从符号条目取源码名，后续由打印器加 @。
            const auto& name = lval->entry->getName();
            // B07 【讲解】 形状向量非空时按聚合处理。即使数组只有一个元素，形状仍需保留。
            if (!attr.arrayDims.empty())
            {
                // B07 【讲解】 把类型、名字和完整属性封装成全局定义。打印器会读取形状和初值前缀。
                m->globalVars.push_back(new GlbVarDeclInst(type, name, attr));
                // B07 【讲解】 当前对象已经写进模块，直接访问下一个声明器。
                continue;
            }

            // B07 【讲解】 初值指针缺省为空，对应打印器的全局零初值路径。
            Operand* init = nullptr;
            // B07 【讲解】 前端标记存在初始化时，才读取实际折叠结果。
            if (attr.isInitialized)
            {
                // B07 【讲解】 float 全局量取浮点值并生成浮点操作数。
                if (type == DataType::F32)
                    // B07 【讲解】 getImmeF32Operand 把折叠结果封装为 LLVM 浮点立即数。
                    init = getImmeF32Operand(attr.constValue.getFloat());
                else
                    // B07 【讲解】 整数全局量从 constValue 取整型，包装成 i32 字面操作数。
                    init = getImmeI32Operand(attr.constValue.getInt());
            }
            // B07 【讲解】 构造标量版本的 GlbVarDeclInst。init 可能为零或其他立即数，也可能为空。
            m->globalVars.push_back(new GlbVarDeclInst(type, name, init));
        }
    }

    /* B07 【讲解】
     * B07 根访问器只处理顶层节点，从 node.getStmts() 取子节点。全局项和函数定义的落点分别是模块的 globalVars 与 functions。
     * B16 检查失败时调用的 llvm.trap 也需要模块级原型。只有函数里发出 call 才会在运行时调用它。
     */
    void ASTCodeGen::visit(FE::AST::Root& node, Module* m)
    {
        // 示例：注册库函数
        // B07 【讲解】 复用框架示例，在遍历顶层之前登记运行库原型。
        libFuncRegister(m);

        // TODO(Lab 3-2): 生成模块级 IR
        // 处理顶层语句：全局变量声明、函数定义等
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement Root IR generation");
        
        // B07 【讲解】 没有顶层语句列表就没有子节点可遍历。
        if (!node.getStmts()) return;
        // B07 【讲解】 保留顶层语句列表顺序，逐个辨认具体节点类型。
        for (auto* stmt : *node.getStmts())
        {
            // B07 【讲解】 命中全局变量声明时，入口仍是 VarDeclStmt 包装节点。
            if (auto* decl = dynamic_cast<FE::AST::VarDeclStmt*>(stmt))
                // B07 【讲解】 把包装节点直接交给全局生成器，输出落入模块的全局定义容器。
                handleGlobalVarDecl(decl, m);
            // B07 【讲解】 函数定义走普通 AST 派发，以 FuncDeclStmt 为入口。
            else if (auto* func = dynamic_cast<FE::AST::FuncDeclStmt*>(stmt))
                // B07 【讲解】 apply 将相同的 m 下传给函数访问器，函数完成后会登记到该模块。
                apply(*this, *func, m);
        }
        // B16 【讲解】 登记无参数且返回 void 的 intrinsic 原型，匹配张量长度失败块中的 call。
        m->funcDecls.push_back(new FuncDeclInst(DataType::VOID, "llvm.trap"));
    }

    // B07 【讲解】 框架工厂。已得到 ptr 时创建类型为 t 的 load，resReg 是这条指令写入的结果编号。
    LoadInst* ASTCodeGen::createLoadInst(DataType t, Operand* ptr, size_t resReg)
    {
        return new LoadInst(t, ptr, getRegOperand(resReg));
    }

    // B07 【讲解】 框架工厂。寄存器版本的 store 先包装 valReg，再把源值和目的地址交给 StoreInst。
    StoreInst* ASTCodeGen::createStoreInst(DataType t, size_t valReg, Operand* ptr)
    {
        return new StoreInst(t, getRegOperand(valReg), ptr);
    }
    // B11 【讲解】 框架重载。连续数组清零、循环下标初值等也可直接传入立即数 Operand*。
    StoreInst* ASTCodeGen::createStoreInst(DataType t, Operand* val, Operand* ptr)
    {
        return new StoreInst(t, val, ptr);
    }

    ArithmeticInst* ASTCodeGen::createArithmeticI32Inst(Operator op, size_t lhsReg, size_t rhsReg, size_t resReg)
    {
        return new ArithmeticInst(
            op, DataType::I32, getRegOperand(lhsReg), getRegOperand(rhsReg), getRegOperand(resReg));
    }
    ArithmeticInst* ASTCodeGen::createArithmeticI32Inst_ImmeLeft(Operator op, int lhsVal, size_t rhsReg, size_t resReg)
    {
        return new ArithmeticInst(
            op, DataType::I32, getImmeI32Operand(lhsVal), getRegOperand(rhsReg), getRegOperand(resReg));
    }
    ArithmeticInst* ASTCodeGen::createArithmeticI32Inst_ImmeAll(Operator op, int lhsVal, int rhsVal, size_t resReg)
    {
        return new ArithmeticInst(
            op, DataType::I32, getImmeI32Operand(lhsVal), getImmeI32Operand(rhsVal), getRegOperand(resReg));
    }
    ArithmeticInst* ASTCodeGen::createArithmeticF32Inst(Operator op, size_t lhsReg, size_t rhsReg, size_t resReg)
    {
        return new ArithmeticInst(
            op, DataType::F32, getRegOperand(lhsReg), getRegOperand(rhsReg), getRegOperand(resReg));
    }
    ArithmeticInst* ASTCodeGen::createArithmeticF32Inst_ImmeLeft(
        Operator op, float lhsVal, size_t rhsReg, size_t resReg)
    {
        return new ArithmeticInst(
            op, DataType::F32, getImmeF32Operand(lhsVal), getRegOperand(rhsReg), getRegOperand(resReg));
    }
    ArithmeticInst* ASTCodeGen::createArithmeticF32Inst_ImmeAll(Operator op, float lhsVal, float rhsVal, size_t resReg)
    {
        return new ArithmeticInst(
            op, DataType::F32, getImmeF32Operand(lhsVal), getImmeF32Operand(rhsVal), getRegOperand(resReg));
    }

    IcmpInst* ASTCodeGen::createIcmpInst(ICmpOp cond, size_t lhsReg, size_t rhsReg, size_t resReg)
    {
        return new IcmpInst(DataType::I32, cond, getRegOperand(lhsReg), getRegOperand(rhsReg), getRegOperand(resReg));
    }
    IcmpInst* ASTCodeGen::createIcmpInst_ImmeRight(ICmpOp cond, size_t lhsReg, int rhsVal, size_t resReg)
    {
        return new IcmpInst(
            DataType::I32, cond, getRegOperand(lhsReg), getImmeI32Operand(rhsVal), getRegOperand(resReg));
    }
    FcmpInst* ASTCodeGen::createFcmpInst(FCmpOp cond, size_t lhsReg, size_t rhsReg, size_t resReg)
    {
        return new FcmpInst(DataType::F32, cond, getRegOperand(lhsReg), getRegOperand(rhsReg), getRegOperand(resReg));
    }
    FcmpInst* ASTCodeGen::createFcmpInst_ImmeRight(FCmpOp cond, size_t lhsReg, float rhsVal, size_t resReg)
    {
        return new FcmpInst(
            DataType::F32, cond, getRegOperand(lhsReg), getImmeF32Operand(rhsVal), getRegOperand(resReg));
    }

    FP2SIInst* ASTCodeGen::createFP2SIInst(size_t srcReg, size_t destReg)
    {
        return new FP2SIInst(getRegOperand(srcReg), getRegOperand(destReg));
    }
    SI2FPInst* ASTCodeGen::createSI2FPInst(size_t srcReg, size_t destReg)
    {
        return new SI2FPInst(getRegOperand(srcReg), getRegOperand(destReg));
    }
    ZextInst* ASTCodeGen::createZextInst(size_t srcReg, size_t destReg, size_t srcBits, size_t destBits)
    {
        ASSERT(srcBits == 1 && destBits == 32 && "Currently only support i1 to i32 zext");
        return new ZextInst(DataType::I1, DataType::I32, getRegOperand(srcReg), getRegOperand(destReg));
    }

    // B09 【讲解】 框架工厂。以 t 与 dims 构造 GEP 的源元素或聚合类型，is 为 i32 下标列表。结果仍是地址。
    GEPInst* ASTCodeGen::createGEP_I32Inst(
        DataType t, Operand* ptr, std::vector<int> dims, std::vector<Operand*> is, size_t resReg)
    {
        return new GEPInst(t, DataType::I32, ptr, getRegOperand(resReg), dims, is);
    }

    // B07 【讲解】 框架工厂。形参的 LLVM 类型和实际操作数已整理在 args 中，这个重载额外接收返回寄存器。
    CallInst* ASTCodeGen::createCallInst(DataType t, std::string funcName, CallInst::argList args, size_t resReg)
    {
        return new CallInst(t, funcName, args, getRegOperand(resReg));
    }
    CallInst* ASTCodeGen::createCallInst(DataType t, std::string funcName, CallInst::argList args)
    {
        return new CallInst(t, funcName, args);
    }
    CallInst* ASTCodeGen::createCallInst(DataType t, std::string funcName, size_t resReg)
    {
        return new CallInst(t, funcName, getRegOperand(resReg));
    }
    // B07 【讲解】 框架工厂。无参数的 void 调用走带函数名的重载，结果寄存器无需分配。
    CallInst* ASTCodeGen::createCallInst(DataType t, std::string funcName) { return new CallInst(t, funcName); }

    RetInst* ASTCodeGen::createRetInst() { return new RetInst(DataType::VOID); }
    RetInst* ASTCodeGen::createRetInst(DataType t, size_t retReg) { return new RetInst(t, getRegOperand(retReg)); }
    RetInst* ASTCodeGen::createRetInst(int val) { return new RetInst(DataType::I32, getImmeI32Operand(val)); }
    RetInst* ASTCodeGen::createRetInst(float val) { return new RetInst(DataType::F32, getImmeF32Operand(val)); }

    // B08 【讲解】 框架工厂。将条件编号包装成寄存器操作数，把真、假目标包装成标签操作数。
    BrCondInst* ASTCodeGen::createBranchInst(size_t condReg, size_t trueTar, size_t falseTar)
    {
        return new BrCondInst(getRegOperand(condReg), getLabelOperand(trueTar), getLabelOperand(falseTar));
    }
    BrUncondInst* ASTCodeGen::createBranchInst(size_t tar) { return new BrUncondInst(getLabelOperand(tar)); }

    AllocaInst* ASTCodeGen::createAllocaInst(DataType t, size_t ptrReg)
    {
        return new AllocaInst(t, getRegOperand(ptrReg));
    }
    AllocaInst* ASTCodeGen::createAllocaInst(DataType t, size_t ptrReg, std::vector<int> dims)
    {
        return new AllocaInst(t, getRegOperand(ptrReg), dims);
    }

    /* B07 【讲解】
     * B07 框架接口。这里按源、目标 LLVM 类型组织转换列表。列表里的中间结果先定义，最终结果占最新编号。
     * B08 条件求值用这套路径转为 i1。float 路径的谓词是 one（ordered and not equal），按当前源码的实际指令阅读。
     */
    std::list<Instruction*> ASTCodeGen::createTypeConvertInst(DataType from, DataType to, size_t srcReg)
    {
        // B07 【讲解】 from 与 to 相同可直接复用原值，因此返回空列表。
        if (from == to) return {};
        ASSERT((from == DataType::I1) || (from == DataType::I32) || (from == DataType::F32));
        ASSERT((to == DataType::I1) || (to == DataType::I32) || (to == DataType::F32));

        std::list<Instruction*> insts;

        switch (from)
        {
            case DataType::I1:
            {
                switch (to)
                {
                    case DataType::I32:
                    {
                        size_t    destReg = getNewRegId();
                        ZextInst* zext    = createZextInst(srcReg, destReg, 1, 32);
                        insts.push_back(zext);
                        break;
                    }
                    case DataType::F32:
                    {
                        size_t    i32Reg = getNewRegId();
                        ZextInst* zext   = createZextInst(srcReg, i32Reg, 1, 32);
                        insts.push_back(zext);
                        size_t f32Reg = getNewRegId();
                        insts.push_back(createSI2FPInst(i32Reg, f32Reg));
                        break;
                    }
                    default: ERROR("Type conversion not supported");
                }
                break;
            }
            case DataType::I32:
            {
                switch (to)
                {
                    case DataType::I1:
                    {
                        size_t    destReg = getNewRegId();
                        IcmpInst* icmp    = createIcmpInst_ImmeRight(ICmpOp::NE, srcReg, 0, destReg);
                        insts.push_back(icmp);
                        break;
                    }
                    case DataType::F32:
                    {
                        size_t destReg = getNewRegId();
                        insts.push_back(createSI2FPInst(srcReg, destReg));
                        break;
                    }
                    default: ERROR("Type conversion not supported");
                }
                break;
            }
            case DataType::F32:
            {
                switch (to)
                {
                    case DataType::I1:
                    {
                        size_t    destReg = getNewRegId();
                        FcmpInst* fcmp    = createFcmpInst_ImmeRight(FCmpOp::ONE, srcReg, 0.0f, destReg);
                        insts.push_back(fcmp);
                        break;
                    }
                    case DataType::I32:
                    {
                        size_t destReg = getNewRegId();
                        insts.push_back(createFP2SIInst(srcReg, destReg));
                        break;
                    }
                    default: ERROR("Type conversion not supported");
                }
                break;
            }
            default: ERROR("Type conversion not supported");
        }

        return insts;
    }
    
    // B07 【讲解】 本接口在已设置 curBlock 的生成阶段调用，供分支和函数收尾检查。
    bool ASTCodeGen::currentBlockTerminated() const
    {
        // B07 【讲解】 空块仍可写入指令。有内容时以末尾指令的 isTerminator() 判断还能否追加后继。
        return !curBlock->insts.empty() && curBlock->insts.back()->isTerminator();
    }

    /* B07 【讲解】
     * B07 固定 alloca 和初始化指令的插入点不同。入口块负责分配，声明所在块负责求值与写入。
     * B16 动态元素数量的 alloca 由 allocateTensorTemp 处理，等入口中的长度计算指令有定义后再插入。
     */
    // B07 【讲解】 进入函数后，第一个创建的块编号是 0。这个接口返回新存储槽的地址编号。
    size_t ASTCodeGen::newEntryAlloca(DataType type, const std::vector<int>& dims)
    {
        // B07 【讲解】 新编号将由 alloca 定义，区别于稍后 store 写入槽内的值。
        size_t reg = getNewRegId();
        // B07 【讲解】 createAllocaInst 构造对象。块的 insertFront 把它放在入口，即使当前处理的声明出现在循环体里面。
        getBlock(0)->insertFront(createAllocaInst(type, reg, dims));
        // B07 【讲解】 返回的 reg 供声明访问器登记，以及随后包装为 store 或 GEP 的地址操作数。
        return reg;
    }

    // B07 【讲解】 传带语义属性的表达式。生成动作可推进 curBlock，例如逻辑短路会切到汇合块。
    size_t ASTCodeGen::genExpr(FE::AST::ExprNode& node, Module* m)
    {
        // B07 【讲解】 apply 选择节点的实际 visit 重载。已生成的指令通过访问器进入相应基本块。
        apply(*this, node, m);
        // B07 【讲解】 读取本次访问最后分配的编号。调用方按节点属性解释它是标量结果还是地址。
        return getMaxReg();
    }

    // B07 【讲解】 将已有结果从 from 转换到 to，调用处无需关心需要一条还是两条指令。
    size_t ASTCodeGen::castReg(size_t reg, DataType from, DataType to)
    {
        // B07 【讲解】 同类型时直接交回旧编号，避免读取不相关的最大编号。
        if (from == to) return reg;
        // B07 【讲解】 按工厂给出的依赖顺序插入每条转换。当前块取表达式求值完成后的插入点。
        for (auto* inst : createTypeConvertInst(from, to, reg)) insert(inst);
        // B07 【讲解】 最新编号是最后一条转换的结果，供下一条算术、store、call 或 ret 使用。
        return getMaxReg();
    }

}  // namespace ME
