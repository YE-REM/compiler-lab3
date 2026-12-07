#ifndef __MIDDLEEND_VISITOR_CODEGEN_AST_CODEGEN_H__
#define __MIDDLEEND_VISITOR_CODEGEN_AST_CODEGEN_H__

#include <frontend/ast/ast_visitor.h>
#include <frontend/ast/ast.h>
#include <frontend/ast/decl.h>
#include <frontend/ast/expr.h>
#include <frontend/ast/stmt.h>
#include <middleend/ir_defs.h>
#include <middleend/module/ir_module.h>
#include <debug.h>
#include <list>

/*
 * Lab 3-2: 中间代码生成 (IR Generation)
 *
 * 本文件定义了 `ME::ASTCodeGen`，用于遍历 AST 并生成 IR。
 *
 * 已保留的示例实现（可作为参考，不要求修改）:
 * - `libFuncRegister`：注册评测用/内建库函数的 IR 声明
 * - `visit(FE::AST::LiteralExpr&)`：字面量到常量指令的基本转换
 * - `visit(FE::AST::ExprStmt&)`：顺序访问表达式语句的最小示例
 *
 * 剩余的 visit 与辅助方法需你给出具体实现
 *
 * 生成 IR 的基本约束与提示:
 * - 基本块必须以终结指令结尾（ret/br）。如无法静态判定，需补充安全的“收尾”ret。
 *   即，你可能需要在所有基本块生成结束后，手动补充 ret 指令。
 * - 按需进行类型转换（i1 <-> i32、i32 <-> f32），保持算术/比较操作数类型一致。
 * - 变量：局部使用 alloca+store 初始化；数组索引使用 GEP（getelementptr) 取址；全局需在 Module 层声明。
 * - 控制流：为 if/while/for 构造清晰的 cond/body/step/end 等基本块，并正确连边。
 * - 调用：准备参数寄存器，必要时插入转换；根据返回类型决定是否分配返回寄存器。
 */

namespace ME
{
    /* B07 【讲解】
     * B07 从 AST 节点到 IR 的接口在这里约定了两个类型。visit 返回 void，访问时额外接收 Module*。
     * B07 表达式的值通过当前函数的最新结果寄存器交接，模块、函数和基本块负责接收对象。
     */
    using CodeGen_t = FE::AST::Visitor_t<void, Module*>;

    struct UnaryOperators;
    struct BinaryOperators;

    class ASTCodeGen : public CodeGen_t
    {
        friend struct UnaryOperators;
        friend struct BinaryOperators;

      private:
        // B07 【讲解】 框架接口。Entry* 是前端统一使用的名字标识。全局变量访问可以直接取回语义阶段登记的 VarAttr。
        const std::map<FE::Sym::Entry*, FE::AST::VarAttr>&       glbSymbols;
        // B07 【讲解】 框架接口。函数名映射到声明节点，生成 call 时从节点取形参顺序、类型和返回形状。
        const std::map<FE::Sym::Entry*, FE::AST::FuncDeclStmt*>& funcDecls;
        Function*                                                curFunc;
        Block*                                                   curBlock;
        // B08 【讲解】 每层循环把 continue 目的块放在 first，把 break 目的块放在 second。离开内层前弹出这一对。
        std::vector<std::pair<size_t, size_t>>                    loopStack;  // (continue, break)
        // B16 【讲解】 地址寄存器编号映射到保存实际首维的 IR 操作数。整张量地址换编号时，需要传递对应的长度。
        std::map<size_t, Operand*>                              tensorFirstDims;
        // B16 【讲解】 当前函数的隐藏返回缓冲区地址。分配出的寄存器从 1 开始，因此 0 可表示没有这种形参。
        size_t                                                   tensorReturnBuffer = 0;
        class RegTab
        {
          public:
            struct Scope
            {
                std::map<FE::Sym::Entry*, size_t> sym2Reg;
                Scope*                            parent;

                Scope(Scope* parent = nullptr) : sym2Reg(), parent(parent) {}
                ~Scope() = default;
            };
            Scope* curScope;

          public:
            RegTab() : curScope(new Scope(nullptr)) {}
            ~RegTab()
            {
                Scope* scope = curScope;
                while (scope)
                {
                    Scope* parent = scope->parent;
                    delete scope;
                    scope = parent;
                }
            }

          public:
            // B07 【讲解】 框架接口。声明时登记 Entry 到存储编号的映射，赋值与读取共用该编号。
            void   addSymbol(FE::Sym::Entry* entry, size_t reg) { curScope->sym2Reg[entry] = reg; }
            // B07 【讲解】 框架接口。沿 parent 链查同一个 Entry，内层声明优先命中。
            size_t getReg(FE::Sym::Entry* entry)
            {
                Scope* scope = curScope;
                while (scope)
                {
                    if (scope->sym2Reg.find(entry) != scope->sym2Reg.end()) return scope->sym2Reg[entry];
                    scope = scope->parent;
                }
                // B07 【讲解】 框架接口。查无局部名字时返回全 1 的 size_t。getLValueAddress 据此回退到全局表。
                return static_cast<size_t>(-1);
            }

            // B07 【讲解】 框架接口。进入函数、块和 for 作用域时压入独立映射。
            void enterScope() { curScope = new Scope(curScope); }
            void exitScope()
            {
                ASSERT(curScope != nullptr && "No scope to exit");
                Scope* parent = curScope->parent;
                delete curScope;
                curScope = parent;
            }
        } name2reg;
        // B07 【讲解】 框架字段。已查到地址之后，从这里恢复对象的完整形状及 isPointer 约定，供 GEP 使用。
        std::map<size_t, FE::AST::VarAttr>        reg2attr;
        std::map<size_t, bool>                    paramPtrTab;  // if the i-th param is a pointer or not
        std::map<FE::AST::LeftValExpr*, Operand*> lval2ptr;

      public:
        /* B07 【讲解】
         * B07 构造时接收 ASTChecker 的两张表并持有引用。驱动在同一个编译流程中同时保留检查器和生成器。
         * B07 curFunc 和 curBlock 要等到开始一个函数才有实际值。全局对象直接进入 Module。
         */
        ASTCodeGen(const std::map<FE::Sym::Entry*, FE::AST::VarAttr>& glbSymbols,
            const std::map<FE::Sym::Entry*, FE::AST::FuncDeclStmt*>&  funcDecls)
            : glbSymbols(glbSymbols),
              funcDecls(funcDecls),
              curFunc(nullptr),
              curBlock(nullptr),
              name2reg(),
              reg2attr(),
              paramPtrTab(),
              lval2ptr()
        {}

      private:
        // Basic AST nodes
        void visit(FE::AST::Root& node, Module* m) override;

        // Declaration nodes
        void visit(FE::AST::Initializer& node, Module* m) override;
        void visit(FE::AST::InitializerList& node, Module* m) override;
        void visit(FE::AST::VarDeclarator& node, Module* m) override;
        void visit(FE::AST::ParamDeclarator& node, Module* m) override;
        void visit(FE::AST::VarDeclaration& node, Module* m) override;

        // Expression nodes
        void visit(FE::AST::LeftValExpr& node, Module* m) override;
        void visit(FE::AST::LiteralExpr& node, Module* m) override;
        void visit(FE::AST::UnaryExpr& node, Module* m) override;
        void visit(FE::AST::BinaryExpr& node, Module* m) override;
        void visit(FE::AST::CallExpr& node, Module* m) override;
        void visit(FE::AST::CommaExpr& node, Module* m) override;

        // Statement nodes
        void visit(FE::AST::ExprStmt& node, Module* m) override;
        void visit(FE::AST::FuncDeclStmt& node, Module* m) override;
        void visit(FE::AST::VarDeclStmt& node, Module* m) override;
        void visit(FE::AST::BlockStmt& node, Module* m) override;
        void visit(FE::AST::ReturnStmt& node, Module* m) override;
        void visit(FE::AST::WhileStmt& node, Module* m) override;
        void visit(FE::AST::IfStmt& node, Module* m) override;
        void visit(FE::AST::BreakStmt& node, Module* m) override;
        void visit(FE::AST::ContinueStmt& node, Module* m) override;
        void visit(FE::AST::ForStmt& node, Module* m) override;

        void handleAssign(FE::AST::LeftValExpr& lhs, FE::AST::ExprNode& rhs, Module* m);
        void handleLogicalAnd(FE::AST::BinaryExpr& node, FE::AST::ExprNode& lhs, FE::AST::ExprNode& rhs, Module* m);
        void handleLogicalOr(FE::AST::BinaryExpr& node, FE::AST::ExprNode& lhs, FE::AST::ExprNode& rhs, Module* m);

      private:
        void libFuncRegister(Module* m);
        void handleGlobalVarDecl(FE::AST::VarDeclStmt* decls, Module* m);

      private:
        void   enterFunc(Function* func) { curFunc = func; }
        // B07 【讲解】 框架接口。设置当前函数，后续块和寄存器编号都由该函数分配。
        void   exitFunc() { curFunc = nullptr; }
        void   enterBlock(Block* block) { curBlock = block; }
        // B08 【讲解】 框架接口。设置插入点。调用点另行写入 br，连接运行时的两个块。
        void   enterBlock(size_t label) { curBlock = curFunc->getBlock(label); }
        void   exitBlock() { curBlock = nullptr; }
        // B08 【讲解】 框架接口。构造并登记块，返回 Block*，可读它的 blockId 作为跳转目标。
        Block* createBlock() { return curFunc->createBlock(); }
        Block* getBlock(size_t label) { return curFunc->getBlock(label); }
        // B07 【讲解】 框架接口。读取已分配的最大编号。genExpr 利用读取发生的时机取得本次结果。
        size_t getMaxReg() { return curFunc->getMaxReg(); }
        size_t getMaxLabel() { return curFunc->getMaxLabel(); }
        // B07 【讲解】 框架接口。递增本函数的寄存器计数并返回新编号，便于让每条有结果的指令定义一个独立值。
        size_t getNewRegId() { return curFunc->getNewRegId(); }
        // B07 【讲解】 框架接口。把现成的指令对象追加到 curBlock->insts。表达式生成后要使用最新的 curBlock。
        void   insert(Instruction* inst) { curBlock->insertBack(inst); }

        /* B07 【讲解】
         * B07 标量路径的接口可按 int x=f(y); 串起来。newEntryAlloca 分配 x，genExpr 递归生成 f(y)，castReg 转型，store 以地址为目标。
         */
        // B07 【讲解】 查询当前块的最后一条指令是否终结该块，供函数收尾和分支连边使用。
        bool   currentBlockTerminated() const;
        // B07 【讲解】 type 是元素或标量类型，dims 为空时分配标量槽，有维度时分配静态聚合。返回地址编号。
        size_t newEntryAlloca(DataType type, const std::vector<int>& dims = {});
        // B07 【讲解】 派发表达式后取最新寄存器编号。算术表达式交出值，数组和张量表达式交出地址。
        size_t genExpr(FE::AST::ExprNode& node, Module* m);
        // B07 【讲解】 from 与 to 指的是 IR 值类型。需要转换时追加对应指令，返回转换后值的编号。
        size_t castReg(size_t reg, DataType from, DataType to);
        // B07 【讲解】 读取左值 Entry 和 indices，根据对象属性计算地址。返回 Operand*，供 load、store 和 GEP 使用。
        Operand* getLValueAddress(FE::AST::LeftValExpr& node, Module* m);

        // B08 【讲解】 把任意合法的标量条件转换成 i1，交给布尔值使用点或 br。
        size_t genBool(FE::AST::ExprNode& node, Module* m);
        // B08 【讲解】 传入真、假块的标签。遇到 && 与 || 时递归安排短路，直接写分支指令。
        void emitCond(FE::AST::ExprNode& node, size_t trueTarget, size_t falseTarget, Module* m);

        /* B14 【讲解】
         * B14 本组接口处理连续元素和张量表达式。逐元素、复制、矩阵乘统一按线性下标向 GEP 交接。
         * B16 动态首维用 Operand* 保存，因此已知立即数和参数寄存器可走同一套接口。
         */
        // B14 【讲解】 offsetReg 是运行时元素下标的编号。返回新 GEP 定义的元素地址编号。
        size_t emitElementPtr(size_t baseReg, DataType elem, size_t offsetReg);
        // B14 【讲解】 offset 本身是 C++ 整数。常量偏移和张量结果的零偏移用这个重载。
        size_t emitElementPtrImme(size_t baseReg, DataType elem, int offset);
        // B14 【讲解】 从 UnaryExpr 取操作符和子表达式。逐元素计算，把临时结果的地址交给外层表达式。
        void emitTensorUnary(FE::AST::UnaryExpr& node, Module* m);
        // B14 【讲解】 从 BinaryExpr 取双方的类型和形状。张量一侧按下标读，标量一侧复用已求出的值。
        void emitTensorElementwise(FE::AST::BinaryExpr& node, Module* m);
        // B15 【讲解】 读取两个二维输入与输出形状，生成 i、j、k 三层循环并留下结果地址。
        void emitTensorMatMul(FE::AST::BinaryExpr& node, Module* m);

        // B16 【讲解】 已知首维返回立即数操作数，动态首维用地址编号查表。
        Operand* tensorFirstDim(size_t reg, const std::vector<int>& dims);
        // B16 【讲解】 以首维乘上已知尾维的积。返回可作为循环上界和 alloca 元素数的操作数。
        Operand* tensorElementCount(Operand* first, const std::vector<int>& dims);
        // B16 【讲解】 inst 是已构造的指令对象。将它插在入口块终结指令之前，使入口定义可供后续块使用。
        void insertBeforeEntryTerminator(Instruction* inst);
        // B16 【讲解】 elem 和 count 决定连续缓冲区的元素类型与数量。返回 alloca 的结果地址编号。
        size_t allocateTensorTemp(DataType elem, Operand* count);
        // B16 【讲解】 lhs 与 rhs 是需要相等的两个 i32 长度操作数。必要时发比较、真/假分支及失败调用。
        void requireSameTensorExtent(Operand* lhs, Operand* rhs);
        // B16 【讲解】 dstReg、srcReg 是两块连续数据的基址，elem 决定每项的取址跨度与读写类型。
        void emitTensorAssign(size_t dstReg, size_t srcReg, DataType elem,
            // B16 【讲解】 dstDims 和 srcDims 分别用于恢复各自首维。匹配后按目标总元素数逐项复制。
            const std::vector<int>& dstDims, const std::vector<int>& srcDims);

      private:
        DataType convert(FE::AST::Type* at);
        // void     handleUnaryCalc(FE::AST::ExprNode& node, FE::AST::Operator uop, Block* block, Module* m);
        // B07 【讲解】 传节点、前端的运算符和当前模块。实现先取操作数，再根据类型表派发。
        void     handleUnaryCalc(FE::AST::ExprNode& node, FE::AST::Operator uop, Module* m);
        void     handleBinaryCalc(
                // FE::AST::ExprNode& lhs, FE::AST::ExprNode& rhs, FE::AST::Operator bop, Block* block, Module* m);
                // B07 【讲解】 传两棵操作数子树。计算时以求值后的类型为准完成提升和指令选择。
                FE::AST::ExprNode& lhs, FE::AST::ExprNode& rhs, FE::AST::Operator bop, Module* m);

      private:
        // B07 【讲解】 框架接口。t 指明从 ptr 读出的值类型，resReg 是 load 定义的编号。
        LoadInst* createLoadInst(DataType t, Operand* ptr, size_t resReg);

        // B07 【讲解】 框架接口。寄存器重载由 valReg 包装值操作数，下面的重载可直接接立即数。
        StoreInst* createStoreInst(DataType t, size_t valReg, Operand* ptr);
        StoreInst* createStoreInst(DataType t, Operand* val, Operand* ptr);

        ArithmeticInst* createArithmeticI32Inst(Operator op, size_t lhsReg, size_t rhsReg, size_t resReg);
        ArithmeticInst* createArithmeticI32Inst_ImmeLeft(Operator op, int lhsVal, size_t rhsReg, size_t resReg);
        ArithmeticInst* createArithmeticI32Inst_ImmeAll(Operator op, int lhsVal, int rhsVal, size_t resReg);
        ArithmeticInst* createArithmeticF32Inst(Operator op, size_t lhsReg, size_t rhsReg, size_t resReg);
        ArithmeticInst* createArithmeticF32Inst_ImmeLeft(Operator op, float lhsVal, size_t rhsReg, size_t resReg);
        ArithmeticInst* createArithmeticF32Inst_ImmeAll(Operator op, float lhsVal, float rhsVal, size_t resReg);

        IcmpInst* createIcmpInst(ICmpOp cond, size_t lhsReg, size_t rhsReg, size_t resReg);
        IcmpInst* createIcmpInst_ImmeRight(ICmpOp cond, size_t lhsReg, int rhsVal, size_t resReg);
        FcmpInst* createFcmpInst(FCmpOp cond, size_t lhsReg, size_t rhsReg, size_t resReg);
        FcmpInst* createFcmpInst_ImmeRight(FCmpOp cond, size_t lhsReg, float rhsVal, size_t resReg);

        FP2SIInst* createFP2SIInst(size_t srcReg, size_t destReg);
        SI2FPInst* createSI2FPInst(size_t srcReg, size_t destReg);
        ZextInst*  createZextInst(size_t srcReg, size_t destReg, size_t srcBits, size_t destBits);

        // B09 【讲解】 框架接口。t、dims 确定 GEP 源类型，ptr 提供基址，is 是按顺序排列的 i32 下标。
        GEPInst* createGEP_I32Inst(
            DataType t, Operand* ptr, std::vector<int> dims, std::vector<Operand*> is, size_t resReg);

        // B07 【讲解】 框架接口。args 是类型和操作数的有序表。有返回值时 resReg 接 call 的结果。
        CallInst* createCallInst(DataType t, std::string funcName, CallInst::argList args, size_t resReg);
        CallInst* createCallInst(DataType t, std::string funcName, CallInst::argList args);
        CallInst* createCallInst(DataType t, std::string funcName, size_t resReg);
        CallInst* createCallInst(DataType t, std::string funcName);

        RetInst* createRetInst();
        RetInst* createRetInst(DataType t, size_t retReg);
        // 下面两个函数仅用于打补丁，如对于下面这个函数：
        /*
            int foo()
            {
                if (1) return 0;
                else return 1;
            }
            在从 AST 翻译到 IR 的过程中，if 语句本身并不知道 then 分支后面没有任何内容了
            因此会 then 对应的基本块会是空的，而 llvm ir 语义要求每个基本块都必须以 terminator instruction 结尾
            因此手动插入一个 ret 指令作为补丁。如果后续做了死代码消除，这些补丁指令会被清理掉
        */
        RetInst* createRetInst(int val);
        RetInst* createRetInst(float val);

        // B08 【讲解】 框架接口。三参数重载为条件跳转，读取 i1 条件并保存两个目标块的标签。
        BrCondInst*   createBranchInst(size_t condReg, size_t trueTar, size_t falseTar);
        BrUncondInst* createBranchInst(size_t tar);

        AllocaInst* createAllocaInst(DataType t, size_t ptrReg);
        AllocaInst* createAllocaInst(DataType t, size_t ptrReg, std::vector<int> dims);

        // B07 【讲解】 框架接口。按顺序返回转换指令列表，由调用处写入求值后的当前块。
        std::list<Instruction*> createTypeConvertInst(DataType from, DataType to, size_t srcReg);
    };
}  // namespace ME

#endif  // __MIDDLEEND_VISITOR_CODEGEN_AST_CODEGEN_H__
