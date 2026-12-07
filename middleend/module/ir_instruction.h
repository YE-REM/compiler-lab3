#ifndef __MIDDLEEND_MODULE_IR_INSTRUCTION_H__
#define __MIDDLEEND_MODULE_IR_INSTRUCTION_H__

#include <middleend/ir_defs.h>
#include <middleend/ir_visitor.h>
#include <middleend/module/ir_operand.h>
#include <frontend/ast/ast_defs.h>
#include <string>
#include <vector>
#include <utility>

#define ENABLE_IRINST_COMMENT

namespace ME
{ /*
   * 本文件定义了LLVM IR的指令类，在完成Lab3-2中间代码生成时，你的一个工作重点就是
   * 根据AST构建这些指令实例。
   * 你可以根据需要自行添加成员变量和函数，辅助你完成实验。
   */
    class Instruction : public Visitable, public InsVisitable
    {
      public:
        Operator opcode;

      public:
#ifndef ENABLE_IRINST_COMMENT
        Instruction(Operator op, const std::string& c = "") : opcode(op) {}
        void        setComment(const std::string& c) {}
        std::string getComment() const
        {
            if (comment.empty()) return "";
            return " ; " + comment;
        }
#else
        std::string comment;
        Instruction(Operator op, const std::string& c = "") : opcode(op), comment(c) {}
        void        setComment(const std::string& c) { comment = c; }
        std::string getComment() const { return ""; }
#endif
        virtual ~Instruction() = default;

      public:
        // B07 【讲解】 框架接口。每种指令由自身字段输出 LLVM 文本。
        virtual std::string toString() const                     = 0;
        // B07 【讲解】 框架接口。模块打印访问器经 accept 分派到具体指令类型，再调用对应的 toString。
        virtual void        accept(Visitor& visitor) override    = 0;
        virtual void        accept(InsVisitor& visitor) override = 0;

        // B08 【讲解】 框架接口。块收尾时通过此虚函数判断最后的指令是否终结该块。
        virtual bool isTerminator() const = 0;
    };

    class LoadInst : public Instruction
    {
      public:
        DataType dt;
        Operand* ptr;
        Operand* res;

      public:
        LoadInst(DataType t, Operand* p, Operand* d, const std::string& c = "")
            : Instruction(Operator::LOAD, c), dt(t), ptr(p), res(d)
        {}
        ~LoadInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    class StoreInst : public Instruction
    {
      public:
        DataType dt;
        Operand* ptr;
        Operand* val;

      public:
        StoreInst(DataType t, Operand* v, Operand* p, const std::string& c = "")
            : Instruction(Operator::STORE, c), dt(t), ptr(p), val(v)
        {}
        ~StoreInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    class ArithmeticInst : public Instruction
    {
      public:
        DataType dt;
        Operand* lhs;
        Operand* rhs;
        Operand* res;

      public:
        ArithmeticInst(Operator op, DataType t, Operand* l, Operand* r, Operand* d, const std::string& c = "")
            : Instruction(op, c), dt(t), lhs(l), rhs(r), res(d)
        {}
        ~ArithmeticInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    class IcmpInst : public Instruction
    {
      public:
        DataType dt;
        ICmpOp   cond;
        Operand* lhs;
        Operand* rhs;
        Operand* res;

      public:
        IcmpInst(DataType t, ICmpOp c, Operand* l, Operand* r, Operand* res)
            : Instruction(Operator::ICMP), dt(t), cond(c), lhs(l), rhs(r), res(res)
        {}
        ~IcmpInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    class FcmpInst : public Instruction
    {
      public:
        DataType dt;
        FCmpOp   cond;
        Operand* lhs;
        Operand* rhs;
        Operand* res;

      public:
        FcmpInst(DataType t, FCmpOp c, Operand* l, Operand* r, Operand* res)
            : Instruction(Operator::FCMP), dt(t), cond(c), lhs(l), rhs(r), res(res)
        {}
        ~FcmpInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    /* B16 【讲解】
     * B16 AllocaInst 的结果是指针。静态维度决定聚合类型，elementCount 决定按标量类型重复分配几项。张量临时缓冲把 dims 留空，再用元素数指定容量。
     * B16 例如 tensorElementCount 用实参首维与已知尾维积生成一个 i32 乘法。allocateTensorTemp 把乘法结果的 Operand* 存到本类的新字段。
     */
    class AllocaInst : public Instruction
    {
      public:
        // B16 【讲解】 框架字段。dt 描述被分配的标量或聚合元素的类型，例如 i32 或 float。
        DataType         dt;
        // B16 【讲解】 框架字段。res 是该 alloca 定义的地址操作数。后续 GEP 以它为基址。
        Operand*         res;
        // B16 【讲解】 框架字段。dims 按从外到内的次序保存静态形状，决定嵌套聚合类型。
        std::vector<int> dims;
        // B16 【讲解】 新增的元素计数。默认 nullptr 继承原标量及固定聚合语义，张量临时分配则填入 i32 立即数或寄存器操作数。
        Operand*         elementCount = nullptr;

      public:
        // B16 【讲解】 复用原构造接口。旧调用方仍只传类型和结果，或再传完整静态维度。
        AllocaInst(DataType t, Operand* r, std::vector<int> d = {}, const std::string& c = "")
            // B16 【讲解】 初始化基类 opcode 和原有三个字段。elementCount 由自己的默认成员初始化或后续显式赋值。
            : Instruction(Operator::ALLOCA, c), dt(t), res(r), dims(d)
        {}
        ~AllocaInst() override = default;

      public:
        // B16 【讲解】 由实现文件选择静态聚合与带计数的标量形式，把指令字段编码为 LLVM 文本。
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        // B16 【讲解】 框架属性。分配指令后还能继续生成内容，当前块要由 br 或 ret 等终结指令收尾。
        virtual bool isTerminator() const override { return false; }
    };

    class BrCondInst : public Instruction
    {
      public:
        Operand* cond;
        Operand* trueTar;
        Operand* falseTar;

      public:
        BrCondInst(Operand* c, Operand* t, Operand* f, const std::string& cm = "")
            : Instruction(Operator::BR_COND, cm), cond(c), trueTar(t), falseTar(f)
        {}
        ~BrCondInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        // B08 【讲解】 框架属性。条件 br 终结本块，之后的代码在它的目标块继续生成。
        virtual bool isTerminator() const override { return true; }
    };

    class BrUncondInst : public Instruction
    {
      public:
        Operand* target;

      public:
        BrUncondInst(Operand* t, const std::string& c = "") : Instruction(Operator::BR_UNCOND, c), target(t) {}
        ~BrUncondInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return true; }
    };

    class GlbVarDeclInst : public Instruction
    {
      public:
        DataType         dt;
        std::string      name;
        Operand*         init;
        // B11 【讲解】 框架字段。全局聚合保存 VarAttr，包含形状与语义阶段准备的初始化常量前缀。
        FE::AST::VarAttr initList;

      public:
        GlbVarDeclInst(DataType t, const std::string& n, Operand* i = nullptr)
            : Instruction(Operator::GLOBAL_VAR), dt(t), name(n), init(i)
        {}
        // B11 【讲解】 复用聚合构造重载。将属性保存到 initList，供全局打印递归读取。
        GlbVarDeclInst(DataType t, const std::string& n, FE::AST::VarAttr il)
            : Instruction(Operator::GLOBAL_VAR), dt(t), name(n), init(nullptr), initList(il)
        {}
        ~GlbVarDeclInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    class CallInst : public Instruction
    {
      public:
        DataType    retType;
        std::string funcName;

        using argType = DataType;
        using argOp   = Operand*;
        using argPair = std::pair<argType, argOp>;
        // B16 【讲解】 框架类型。隐藏返回指针与张量首维加入同一 CallInst 参数表，每项仍是类型和操作数。
        using argList = std::vector<argPair>;
        argList  args;
        Operand* res;

      public:
        CallInst(DataType rt, const std::string& fn, Operand* r = nullptr, const std::string& c = "")
            : Instruction(Operator::CALL, c), retType(rt), funcName(fn), args({}), res(r)
        {}
        CallInst(DataType rt, const std::string& fn, argList a, Operand* r = nullptr, const std::string& c = "")
            : Instruction(Operator::CALL, c), retType(rt), funcName(fn), args(a), res(r)
        {}
        ~CallInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    class RetInst : public Instruction
    {
      public:
        DataType rt;
        Operand* res;

      public:
        RetInst(DataType t, Operand* r = nullptr, const std::string& c = "")
            : Instruction(Operator::RET, c), rt(t), res(r)
        {}
        ~RetInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return true; }
    };

    class FuncDeclInst : public Instruction
    {
      public:
        DataType              retType;
        std::string           funcName;
        std::vector<DataType> argTypes;
        bool                  isVarArg;

      public:
        FuncDeclInst(DataType rt, const std::string& fn, std::vector<DataType> at = {}, bool is_va = false,
            const std::string& c = "")
            : Instruction(Operator::FUNCDECL, c), retType(rt), funcName(fn), argTypes(at), isVarArg(is_va)
        {}
        ~FuncDeclInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    class FuncDefInst : public Instruction
    {
      public:
        DataType    retType;
        std::string funcName;

        using argType = DataType;
        using argOp   = Operand*;
        using argPair = std::pair<argType, argOp>;
        using argList = std::vector<argPair>;
        argList argRegs;

      public:
        FuncDefInst(DataType rt, const std::string& fn, argList ar = {}, const std::string& c = "")
            : Instruction(Operator::FUNCDEF, c), retType(rt), funcName(fn), argRegs(ar)
        {}
        ~FuncDefInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    class GEPInst : public Instruction
    {
      public:
        DataType              dt;
        DataType              idxType;
        Operand*              basePtr;
        Operand*              res;
        std::vector<int>      dims;
        std::vector<Operand*> idxs;

      public:
        GEPInst(
            DataType t, DataType it, Operand* bp, Operand* r, std::vector<int> d = {}, std::vector<Operand*> is = {})
            : Instruction(Operator::GETELEMENTPTR), dt(t), idxType(it), basePtr(bp), res(r), dims(d), idxs(is)
        {}
        ~GEPInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    class SI2FPInst : public Instruction
    {
      public:
        Operand* src;
        Operand* dest;

      public:
        SI2FPInst(Operand* s, Operand* d) : Instruction(Operator::SITOFP), src(s), dest(d) {}
        ~SI2FPInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    class FP2SIInst : public Instruction
    {
      public:
        Operand* src;
        Operand* dest;

      public:
        FP2SIInst(Operand* s, Operand* d) : Instruction(Operator::FPTOSI), src(s), dest(d) {}
        ~FP2SIInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    class ZextInst : public Instruction
    {
      public:
        DataType from;
        DataType to;
        Operand* src;
        Operand* dest;

      public:
        ZextInst(DataType f, DataType t, Operand* s, Operand* d)
            : Instruction(Operator::ZEXT), from(f), to(t), src(s), dest(d)
        {}
        ~ZextInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }

        virtual bool isTerminator() const override { return false; }
    };

    class PhiInst : public Instruction
    {
      public:
        DataType dt;
        Operand* res;

        using ValOp   = Operand*;
        using LabelOp = Operand*;
        std::map<LabelOp, ValOp> incomingVals;  // label -> value

      public:
        PhiInst(DataType t, Operand* r, const std::string& c = "")
            : Instruction(Operator::PHI, c), dt(t), res(r), incomingVals({})
        {}
        ~PhiInst() override = default;

      public:
        virtual std::string toString() const override;
        virtual void        accept(Visitor& visitor) override { visitor.visit(*this); }
        virtual void        accept(InsVisitor& visitor) override { visitor.visit(*this); }
        void                addIncoming(ValOp v, LabelOp l)
        {
            auto it = incomingVals.find(l);
            if (it != incomingVals.end())
            {
                ASSERT(it->second == v && "Inconsistent phi incoming value for the same label");
            }
            incomingVals[l] = v;
        }

        virtual bool isTerminator() const override { return false; }
    };
}  // namespace ME

#endif  // __MIDDLEEND_MODULE_IR_INSTRUCTION_H__
