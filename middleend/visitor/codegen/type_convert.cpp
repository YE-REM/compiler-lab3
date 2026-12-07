#include <middleend/visitor/codegen/ast_codegen.h>

namespace ME
{
    namespace
    {
        std::array<DataType, FE::AST::maxTypeIdx + 1> at2dt = []() {
            std::array<DataType, FE::AST::maxTypeIdx + 1> ret{};
            ret.fill(DataType::UNK);

            ret[static_cast<size_t>(FE::AST::Type_t::UNK)]   = DataType::UNK;
            ret[static_cast<size_t>(FE::AST::Type_t::VOID)]  = DataType::VOID;
            ret[static_cast<size_t>(FE::AST::Type_t::BOOL)]  = DataType::I1;
            ret[static_cast<size_t>(FE::AST::Type_t::INT)]   = DataType::I32;
            ret[static_cast<size_t>(FE::AST::Type_t::LL)]    = DataType::I32;  // treat as I32
            ret[static_cast<size_t>(FE::AST::Type_t::FLOAT)] = DataType::F32;

            return ret;
        }();
    }  // namespace

    /* B07 【讲解】
     * B07 区分类型描述和值的转换。比如 convert(floatType) 得到 DataType::F32，整数寄存器上的 sitofp 由 createTypeConvertInst 系列真正生成。
     */
    DataType ASTCodeGen::convert(FE::AST::Type* at)
    {
        // B07 【讲解】 框架映射。空前端类型给出 UNK，由上层或运算辅助处理类型不支持的内部错误。
        if (!at) return DataType::UNK;
        // B07 【讲解】 框架映射。指针组按 ptr 表示，真正的元素类型由对象属性提供。
        if (at->getTypeGroup() == FE::AST::TypeGroup::POINTER) return DataType::PTR;
        // B07 【讲解】 框架映射。从前端基础类型枚举下标查 LLVM 类型。
        return at2dt[static_cast<size_t>(at->getBaseType())];
    }

    struct UnaryOperators
    {
        // B07 【讲解】 复用框架辅助。一元正号直接保留原寄存器，算术结果的编号仍沿用输入结果。
        static void addInt(ASTCodeGen* codegen, Block* block, size_t srcReg)
        {
            (void)codegen;
            (void)block;
            (void)srcReg;
        }
        static void subInt(ASTCodeGen* codegen, Block* block, size_t srcReg)
        {
            // B07 【讲解】 复用框架辅助。负号构造以字面量 0 为左边的 sub，dest 接收结果。
            size_t          dest = codegen->getNewRegId();
            ArithmeticInst* neg  = codegen->createArithmeticI32Inst_ImmeLeft(Operator::SUB, 0, srcReg, dest);
            block->insert(neg);
        }
        static void notInt(ASTCodeGen* codegen, Block* block, size_t srcReg)
        {
            // B07 【讲解】 复用框架辅助。整数的逻辑非通过 icmp eq x,0 取得 i1。
            size_t    dest    = codegen->getNewRegId();
            IcmpInst* notInst = codegen->createIcmpInst_ImmeRight(ICmpOp::EQ, srcReg, 0, dest);
            block->insert(notInst);
        }

        static void addFloat(ASTCodeGen* codegen, Block* block, size_t srcReg)
        {
            (void)codegen;
            (void)block;
            (void)srcReg;
        }
        static void subFloat(ASTCodeGen* codegen, Block* block, size_t srcReg)
        {
            size_t          dest = codegen->getNewRegId();
            ArithmeticInst* neg  = codegen->createArithmeticF32Inst_ImmeLeft(Operator::FSUB, 0.0f, srcReg, dest);
            block->insert(neg);
        }
        static void notFloat(ASTCodeGen* codegen, Block* block, size_t srcReg)
        {
            // B07 【讲解】 复用框架辅助。浮点逻辑非按当前源码用有序相等谓词与浮点零比较。
            size_t    dest    = codegen->getNewRegId();
            FcmpInst* notInst = codegen->createFcmpInst_ImmeRight(FCmpOp::OEQ, srcReg, 0.0f, dest);
            block->insert(notInst);
        }
    };

    struct BinaryOperators
    {
        static void addInt(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t          dest = codegen->getNewRegId();
            ArithmeticInst* add  = codegen->createArithmeticI32Inst(Operator::ADD, lhsReg, rhsReg, dest);
            block->insert(add);
        }
        static void subInt(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t          dest = codegen->getNewRegId();
            ArithmeticInst* sub  = codegen->createArithmeticI32Inst(Operator::SUB, lhsReg, rhsReg, dest);
            block->insert(sub);
        }
        static void mulInt(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t          dest = codegen->getNewRegId();
            ArithmeticInst* mul  = codegen->createArithmeticI32Inst(Operator::MUL, lhsReg, rhsReg, dest);
            block->insert(mul);
        }
        static void divInt(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t          dest = codegen->getNewRegId();
            // B07 【讲解】 复用框架辅助。整数除法以 DIV 构造，输出到 LLVM 时对应 sdiv。
            ArithmeticInst* div  = codegen->createArithmeticI32Inst(Operator::DIV, lhsReg, rhsReg, dest);
            block->insert(div);
        }
        static void modInt(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t          dest = codegen->getNewRegId();
            // B07 【讲解】 复用框架辅助。整型余数走 MOD。浮点余数的框架接口在下面明确报不支持。
            ArithmeticInst* mod  = codegen->createArithmeticI32Inst(Operator::MOD, lhsReg, rhsReg, dest);
            block->insert(mod);
        }
        static void gtInt(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t    dest = codegen->getNewRegId();
            // B07 【讲解】 复用框架辅助。整型大小关系使用有符号谓词，例如 SGT。
            IcmpInst* gt   = codegen->createIcmpInst(ICmpOp::SGT, lhsReg, rhsReg, dest);
            block->insert(gt);
        }
        static void geInt(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t    dest = codegen->getNewRegId();
            IcmpInst* ge   = codegen->createIcmpInst(ICmpOp::SGE, lhsReg, rhsReg, dest);
            block->insert(ge);
        }
        static void ltInt(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t    dest = codegen->getNewRegId();
            IcmpInst* lt   = codegen->createIcmpInst(ICmpOp::SLT, lhsReg, rhsReg, dest);
            block->insert(lt);
        }
        static void leInt(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t    dest = codegen->getNewRegId();
            IcmpInst* le   = codegen->createIcmpInst(ICmpOp::SLE, lhsReg, rhsReg, dest);
            block->insert(le);
        }
        static void eqInt(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t    dest = codegen->getNewRegId();
            IcmpInst* eq   = codegen->createIcmpInst(ICmpOp::EQ, lhsReg, rhsReg, dest);
            block->insert(eq);
        }
        static void neqInt(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t    dest = codegen->getNewRegId();
            IcmpInst* neq  = codegen->createIcmpInst(ICmpOp::NE, lhsReg, rhsReg, dest);
            block->insert(neq);
        }

        static void addFloat(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t          dest = codegen->getNewRegId();
            ArithmeticInst* add  = codegen->createArithmeticF32Inst(Operator::FADD, lhsReg, rhsReg, dest);
            block->insert(add);
        }
        static void subFloat(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t          dest = codegen->getNewRegId();
            ArithmeticInst* sub  = codegen->createArithmeticF32Inst(Operator::FSUB, lhsReg, rhsReg, dest);
            block->insert(sub);
        }
        static void mulFloat(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t          dest = codegen->getNewRegId();
            ArithmeticInst* mul  = codegen->createArithmeticF32Inst(Operator::FMUL, lhsReg, rhsReg, dest);
            block->insert(mul);
        }
        static void divFloat(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t          dest = codegen->getNewRegId();
            ArithmeticInst* div  = codegen->createArithmeticF32Inst(Operator::FDIV, lhsReg, rhsReg, dest);
            block->insert(div);
        }
        static void modFloat(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            (void)codegen;
            (void)block;
            (void)lhsReg;
            (void)rhsReg;
            ERROR("Float modulo not supported");
        }
        static void gtFloat(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t    dest = codegen->getNewRegId();
            // B07 【讲解】 复用框架辅助。浮点大于使用有序比较谓词 OGT。
            FcmpInst* gt   = codegen->createFcmpInst(FCmpOp::OGT, lhsReg, rhsReg, dest);
            block->insert(gt);
        }
        static void geFloat(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t    dest = codegen->getNewRegId();
            FcmpInst* ge   = codegen->createFcmpInst(FCmpOp::OGE, lhsReg, rhsReg, dest);
            block->insert(ge);
        }
        static void ltFloat(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t    dest = codegen->getNewRegId();
            FcmpInst* lt   = codegen->createFcmpInst(FCmpOp::OLT, lhsReg, rhsReg, dest);
            block->insert(lt);
        }
        static void leFloat(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t    dest = codegen->getNewRegId();
            FcmpInst* le   = codegen->createFcmpInst(FCmpOp::OLE, lhsReg, rhsReg, dest);
            block->insert(le);
        }
        static void eqFloat(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t    dest = codegen->getNewRegId();
            FcmpInst* eq   = codegen->createFcmpInst(FCmpOp::OEQ, lhsReg, rhsReg, dest);
            block->insert(eq);
        }
        static void neqFloat(ASTCodeGen* codegen, Block* block, size_t lhsReg, size_t rhsReg)
        {
            size_t    dest = codegen->getNewRegId();
            FcmpInst* neq  = codegen->createFcmpInst(FCmpOp::ONE, lhsReg, rhsReg, dest);
            block->insert(neq);
        }
    };

    // void ASTCodeGen::handleUnaryCalc(FE::AST::ExprNode& node, FE::AST::Operator uop, Block* block, Module* m)
    /* B07 【讲解】
     * B07 先求唯一操作数，再处理布尔拓宽，从前端一元运算符表选函数。读 -(p&&q) 时，一元指令应在 p&&q 两条路径的汇合块。
     */
    // B07 【讲解】 参数中的 node 是操作数 AST，uop 是前端运算符，m 继续传给子节点。
    void ASTCodeGen::handleUnaryCalc(FE::AST::ExprNode& node, FE::AST::Operator uop, Module* m)
    {
        using UnaryOpFunc                                           = void (*)(ASTCodeGen*, Block*, size_t);
        static std::map<FE::AST::Operator, UnaryOpFunc> unaryIntOps = {
            {FE::AST::Operator::ADD, UnaryOperators::addInt},
            {FE::AST::Operator::SUB, UnaryOperators::subInt},
            {FE::AST::Operator::NOT, UnaryOperators::notInt},
        };
        static std::map<FE::AST::Operator, UnaryOpFunc> unaryFloatOps = {
            {FE::AST::Operator::ADD, UnaryOperators::addFloat},
            {FE::AST::Operator::SUB, UnaryOperators::subFloat},
            {FE::AST::Operator::NOT, UnaryOperators::notFloat},
        };

        // apply(*this, node, m);
        // size_t srcReg = getMaxReg();
        // B07 【讲解】 genExpr 访问操作数并取结果编号。若它涉及短路，也可能改变当前插入点。
        size_t   srcReg  = genExpr(node, m);
        // B07 【讲解】 根据操作数的语义类型得到它当前的 LLVM 类型，用于选择转换。
        DataType srcType = convert(node.attr.val.value.type);

        // B07 【讲解】 bool 的结果为 i1，普通整数运算前需要按这里的规则拓宽。
        if (srcType == DataType::I1)
        {
            // B07 【讲解】 创建从 i1 到 i32 的转换指令，保留布尔的 0 或 1。
            auto convInsts = createTypeConvertInst(srcType, DataType::I32, srcReg);
            // for (auto& inst : convInsts) block->insert(inst);
            // B07 【讲解】 将转换指令写入求值后的 curBlock，保证定义位于操作数有效的位置。
            for (auto& inst : convInsts) insert(inst);
            // B07 【讲解】 从最后分配的编号取得转后的值。
            srcReg  = getMaxReg();
            // B07 【讲解】 更新类型变量，后面按整数辅助函数表派发。
            srcType = DataType::I32;
        }

        ASSERT(srcType == DataType::I32 || srcType == DataType::F32);

        UnaryOpFunc opFunc = nullptr;
        if (srcType == DataType::I32)
            // B07 【讲解】 复用整数辅助表，把源码一元运算符映射到相应函数指针。
            opFunc = unaryIntOps[uop];
        else if (srcType == DataType::F32)
            // B07 【讲解】 复用浮点辅助表，所选函数以 float 输入构造 opcode。
            opFunc = unaryFloatOps[uop];
        else
            ERROR("Unary op type not supported");

        if (!opFunc) ERROR("Unary op not supported");

        // opFunc(this, block, srcReg);
        // B07 【讲解】 将当前的块传给所选辅助函数。它会把自己构造的指令写到这个块。
        opFunc(this, curBlock, srcReg);
    }

    DataType promoteType(DataType t1, DataType t2)
    {
        // B07 【讲解】 框架提升规则。任何一项为浮点，共同操作数类型为浮点。
        if (t1 == DataType::F32 || t2 == DataType::F32) return DataType::F32;
        // B07 【讲解】 若没有浮点但存在整数，就取 i32。
        if (t1 == DataType::I32 || t2 == DataType::I32) return DataType::I32;
        // B07 【讲解】 两个布尔操作数得到基础类型 i1，调用点再执行普通算术的拓宽约定。
        return DataType::I1;
    }

    /* B07 【讲解】
     * B07 先左后右求值。二者可能切换当前块，最终在右侧求值结束的块里转换并执行算术。
     * B07 例 1+2.5：左寄存器先转 float，右侧直接采用已有 float 寄存器，最后发 fadd。例 1<2.5：操作数也先对齐到 float，最终 fcmp 的结果是 i1。
     */
    void ASTCodeGen::handleBinaryCalc(
        // FE::AST::ExprNode& lhs, FE::AST::ExprNode& rhs, FE::AST::Operator bop, Block* block, Module* m)
        // B07 【讲解】 lhs、rhs 是待求值子树，bop 决定选哪个运算辅助函数。
        FE::AST::ExprNode& lhs, FE::AST::ExprNode& rhs, FE::AST::Operator bop, Module* m)
    {
        using BinaryOpFunc                                            = void (*)(ASTCodeGen*, Block*, size_t, size_t);
        static std::map<FE::AST::Operator, BinaryOpFunc> binaryIntOps = {
            {FE::AST::Operator::ADD, BinaryOperators::addInt},
            {FE::AST::Operator::SUB, BinaryOperators::subInt},
            {FE::AST::Operator::MUL, BinaryOperators::mulInt},
            {FE::AST::Operator::DIV, BinaryOperators::divInt},
            {FE::AST::Operator::MOD, BinaryOperators::modInt},
            {FE::AST::Operator::GT, BinaryOperators::gtInt},
            {FE::AST::Operator::GE, BinaryOperators::geInt},
            {FE::AST::Operator::LT, BinaryOperators::ltInt},
            {FE::AST::Operator::LE, BinaryOperators::leInt},
            {FE::AST::Operator::EQ, BinaryOperators::eqInt},
            {FE::AST::Operator::NEQ, BinaryOperators::neqInt},
        };
        static std::map<FE::AST::Operator, BinaryOpFunc> binaryFloatOps = {
            {FE::AST::Operator::ADD, BinaryOperators::addFloat},
            {FE::AST::Operator::SUB, BinaryOperators::subFloat},
            {FE::AST::Operator::MUL, BinaryOperators::mulFloat},
            {FE::AST::Operator::DIV, BinaryOperators::divFloat},
            {FE::AST::Operator::MOD, BinaryOperators::modFloat},
            {FE::AST::Operator::GT, BinaryOperators::gtFloat},
            {FE::AST::Operator::GE, BinaryOperators::geFloat},
            {FE::AST::Operator::LT, BinaryOperators::ltFloat},
            {FE::AST::Operator::LE, BinaryOperators::leFloat},
            {FE::AST::Operator::EQ, BinaryOperators::eqFloat},
            {FE::AST::Operator::NEQ, BinaryOperators::neqFloat},
        };

        // apply(*this, lhs, m);
        // size_t lhsReg = getMaxReg();
        // apply(*this, rhs, m);
        // size_t rhsReg = getMaxReg();
        // B07 【讲解】 先生成左侧，保存第一个已定义的结果编号。
        size_t lhsReg = genExpr(lhs, m);
        // B07 【讲解】 再生成右侧，保留右值编号，后续使用此次访问完成后的当前块。
        size_t rhsReg = genExpr(rhs, m);

        // B07 【讲解】 获取左右子树各自的语义类型，区分当前实际值类型和稍后共同类型。
        DataType lhsType = convert(lhs.attr.val.value.type);
        DataType rhsType = convert(rhs.attr.val.value.type);
        ASSERT(lhsType == DataType::I1 || lhsType == DataType::I32 || lhsType == DataType::F32);
        ASSERT(rhsType == DataType::I1 || rhsType == DataType::I32 || rhsType == DataType::F32);
        // B07 【讲解】 计算共同操作数类型，为左右两个值选定同一 LLVM 类型。
        DataType pType = promoteType(lhsType, rhsType);

        // if (pType == DataType::I1)
        // {
            // auto lhsConvInsts = createTypeConvertInst(pType, DataType::I32, lhsReg);
            // for (auto& inst : lhsConvInsts) block->insert(inst);
            // lhsReg = getMaxReg();
            // auto rhsConvInsts = createTypeConvertInst(pType, DataType::I32, rhsReg);
            // for (auto& inst : rhsConvInsts) block->insert(inst);
            // rhsReg = getMaxReg();
            // pType = DataType::I32;
        // }
        // else if (lhsType != pType)
        // {
            // auto convInsts = createTypeConvertInst(lhsType, pType, lhsReg);
            // for (auto& inst : convInsts) block->insert(inst);
            // lhsReg = getMaxReg();
        // }
        // else if (rhsType != pType)
        // {
            // auto convInsts = createTypeConvertInst(rhsType, pType, rhsReg);
            // for (auto& inst : convInsts) block->insert(inst);
            // rhsReg = getMaxReg();
        // }
        // B07 【讲解】 若双方都为 i1，把普通二元路径的共同类型提升为 i32。
        if (pType == DataType::I1) pType = DataType::I32;

        // B07 【讲解】 转换左侧到共同类型，并更新左值编号。已经相同时复用原编号。
        lhsReg = castReg(lhsReg, lhsType, pType);
        // B07 【讲解】 对右侧执行同一规则，使生成的 LLVM 双操作数指令满足类型一致。
        rhsReg = castReg(rhsReg, rhsType, pType);

        BinaryOpFunc opFunc = nullptr;
        if (pType == DataType::I32)
            // B07 【讲解】 根据整数 opcode 表定位辅助函数。最终比较仍可能生成 i1。
            opFunc = binaryIntOps[bop];
        else if (pType == DataType::F32)
            // B07 【讲解】 若共同类型是 float，用同前端运算符索引浮点函数表。
            opFunc = binaryFloatOps[bop];
        else
            ERROR("Binary op type not supported");

        if (!opFunc) ERROR("Binary op not supported");
        // opFunc(this, block, lhsReg, rhsReg);
        // B07 【讲解】 选中的函数收到求完两侧及转换后的 curBlock，使用已对齐的寄存器构造最终指令。
        opFunc(this, curBlock, lhsReg, rhsReg);
    }
}  // namespace ME
