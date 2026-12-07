#include <middleend/module/ir_instruction.h>
#include <debug.h>
#include <numeric>
#include <sstream>

namespace ME
{
    std::string LoadInst::toString() const
    {
        std::stringstream ss;
        // B07 【讲解】 框架打印接口。输出结果寄存器、被读出的值类型和地址，能够对应回 createLoadInst 的参数。
        ss << res << " = load " << dt << ", ptr " << ptr << getComment();
        return ss.str();
    }

    std::string StoreInst::toString() const
    {
        std::stringstream ss;
        // B07 【讲解】 框架打印接口。先给出要写入的值，再给出作为目的地址的 ptr。
        ss << "store " << dt << " " << val << ", ptr " << ptr << getComment();
        return ss.str();
    }

    std::string ArithmeticInst::toString() const
    {
        std::stringstream ss;
        ss << res << " = " << opcode << " " << dt << " " << lhs << ", " << rhs << getComment();
        return ss.str();
    }

    std::string IcmpInst::toString() const
    {
        std::stringstream ss;
        ss << res << " = icmp " << cond << " " << dt << " " << lhs << ", " << rhs << getComment();
        return ss.str();
    }

    std::string FcmpInst::toString() const
    {
        std::stringstream ss;
        ss << res << " = fcmp " << cond << " " << dt << " " << lhs << ", " << rhs << getComment();
        return ss.str();
    }

    /* B16 【讲解】
     * B16 newEntryAlloca 可以传固定维度。allocateTensorTemp 构造空 dims 的标量形态再填写 elementCount，这里将元素数接在类型后。
     * B16 例如 dt 为 I32 且 count 是参数寄存器时，形态为 %reg_10 = alloca i32, i32 %reg_9。静态聚合仍从 dims 拼出嵌套数组。
     */
    std::string AllocaInst::toString() const
    {
        std::stringstream ss;
        // B16 【讲解】 框架代码。先输出 alloca 定义的结果和操作符。下面再补静态类型和可能的数量。
        ss << res << " = alloca ";
        // if (dims.empty()) { ss << dt << getComment(); }
        // B16 【讲解】 形状为空时进入标量形态。这个形态既支持一个元素，也支持按 count 连续分配。
        if (dims.empty())
        {
            // B16 【讲解】 输出单个元素的 LLVM 类型，决定每项所占的字节数。
            ss << dt;
            // B16 【讲解】 elementCount 有值时接上 i32 计数。流输出按 Operand 的实际种类形成常量或寄存器。
            if (elementCount) ss << ", i32 " << elementCount;
            // B16 【讲解】 可选的指令注释由框架接口提供；计数字段已在此之前输出。
            ss << getComment();
        }
        else
        {
            // B16 【讲解】 框架静态路径。每个 dim 输出一层数组开头，最里层内容是标量元素类型。
            for (int dim : dims) ss << "[" << dim << " x ";
            // B16 【讲解】 框架静态路径。给全部维度补足右方括号，保留例如 [1 x i32] 这样的形状。
            ss << dt << std::string(dims.size(), ']') << getComment();
        }
        return ss.str();
    }

    std::string BrCondInst::toString() const
    {
        std::stringstream ss;
        // B08 【讲解】 框架打印接口。cond 是 i1，后面两个标签分别接真、假方向。
        ss << "br i1 " << cond << ", label " << trueTar << ", label " << falseTar << getComment();
        return ss.str();
    }

    std::string BrUncondInst::toString() const
    {
        std::stringstream ss;
        ss << "br label " << target << getComment();
        return ss.str();
    }

    /* B11 【讲解】
     * B11 追踪 int a[2][3]={{1}};。属性记录完整 [2,3] 形状及显式常量前缀，后续未保存的元素按零处理。
     * B11 当第二行的起点 3 已越过前缀，可以直接打印整行类型 [3 x i32] 和 zeroinitializer。
     */
    void initArrayGlb(
        std::ostream& s, DataType type, const FE::AST::VarAttr& v, size_t dimDph, size_t beginPos, size_t endPos)
    {
        // B11 【讲解】 当前子对象的第一个线性位置已越过已保存前缀时，整个子对象的数据都可以按零表示。
        if (beginPos >= v.initList.size())
        {
            // B11 【讲解】 从当前深度依次输出剩余维度的类型前缀。已经递归到元素层时循环为空。
            for (size_t i = dimDph; i < v.arrayDims.size(); ++i) s << "[" << v.arrayDims[i] << " x ";
            // B11 【讲解】 拼上标量元素类型与各层右括号，再给这个拼好的类型配一个 zeroinitializer。
            s << type << std::string(v.arrayDims.size() - dimDph, ']') << " zeroinitializer";
            // B11 【讲解】 子对象已完整打印，避免再深入逐项输出尾零。
            return;
        }
        // B11 【讲解】 复用框架路径。根层可检测已保存前缀全零，从而把整个对象也写作 zeroinitializer。
        if (dimDph == 0)
        {
            bool allZero = true;
            // B11 【讲解】 只检查前端实际保存的常量前缀，缺省的其余元素按零计。
            for (auto& initVal : v.initList)
            {
                if (initVal.type == FE::AST::boolType || initVal.type == FE::AST::intType ||
                    initVal.type == FE::AST::llType)
                {
                    int iv = initVal.getInt();
                    if (iv != 0) allZero = false;
                }
                if (initVal.type == FE::AST::floatType)
                {
                    float fv = initVal.getFloat();
                    if (fv != 0.0f) allZero = false;
                }
                if (!allZero) break;
            }

            if (allZero)
            {
                // B11 【讲解】 根层命中全零路径时，用原始的全部维度写出聚合类型。
                for (size_t i = 0; i < v.arrayDims.size(); ++i) s << "[" << v.arrayDims[i] << " x ";
                s << type << std::string(v.arrayDims.size(), ']') << " zeroinitializer";
                return;
            }
        }

        // if (beginPos == endPos)
        /* B11 【讲解】
         * B11 递归是否到达标量由深度判断。int a[1]={7}; 在深度 0 仍为一层聚合，深度 1 才输出 i32 7。
         */
        // B11 【讲解】 深度用尽才进入标量打印。一段容量正好为一的聚合也保留聚合类型。
        if (dimDph == v.arrayDims.size())
        {
            switch (type)
            {
                case DataType::I1:
                case DataType::I32:
                // B11 【讲解】 框架叶子。当前位置仍在前缀时，用保存的整型常量输出单个元素。
                case DataType::I64: s << type << " " << v.initList[beginPos].getInt(); break;
                case DataType::F32:
                    // B11 【讲解】 框架叶子。浮点常量使用对应 LLVM 浮点字面量的位表示，输出后恢复十进制流状态。
                    s << type << " 0x" << std::hex << FLOAT_TO_DOUBLE_BITS(v.initList[beginPos].getFloat()) << std::dec;
                    break;
                default: ERROR("Unsupported data type in global array init");
            }
            return;
        }

        /* B11 【讲解】
         * B11 复用框架的递归打印。先计算子对象的行主序跨度，再用子对象起点和深度进入下一层。
         */
        for (size_t i = dimDph; i < v.arrayDims.size(); ++i) s << "[" << v.arrayDims[i] << " x ";
        // B11 【讲解】 框架递归。先输出当前位置的聚合类型，再开具体的子对象列表。
        s << type << std::string(v.arrayDims.size() - dimDph, ']') << " [";

        // B11 【讲解】 计算尾维积，即下一层每个子对象占多少标量槽。对形状 [2,3] 的根层，步长为 3。
        int step = std::accumulate(v.arrayDims.begin() + dimDph + 1, v.arrayDims.end(), 1, std::multiplies<int>());
        // B11 【讲解】 按当前维的长度枚举子对象，维度 1 也会正常枚举一个成员。
        for (int i = 0; i < v.arrayDims[dimDph]; ++i)
        {
            if (i != 0) s << ",";
            // B11 【讲解】 下一层深度为 dimDph+1，成员 i 的区间起点为 beginPos+i*step，终点为下一成员的起点减一。
            initArrayGlb(s, type, v, dimDph + 1, beginPos + i * step, beginPos + (i + 1) * step - 1);
        }

        s << "]";
    }
    std::string GlbVarDeclInst::toString() const
    {
        std::stringstream ss;
        // B11 【讲解】 输出模块级定义的 @name 和 global。全局定义早已存在 Module::globalVars 中。
        ss << "@" << name << " = global ";
        // B11 【讲解】 无维度为标量路径，有维度调用聚合打印器。
        if (initList.arrayDims.empty())
        {
            ss << dt << " ";
            if (init)
                ss << init;
            else
                // B11 【讲解】 无显式标量初值则用零初始化字面表示。
                ss << "zeroinitializer";
        }
        else
        {
            size_t step = 1;
            for (int dim : initList.arrayDims) step *= dim;
            // B11 【讲解】 聚合从深度 0、线性下标 0 开始，step-1 是对象最后一个元素的位置。
            initArrayGlb(ss, dt, initList, 0, 0, step - 1);
        }
        ss << getComment();
        return ss.str();
    }

    std::string CallInst::toString() const
    {
        std::stringstream ss;
        if (retType != DataType::VOID) ss << res << " = ";
        // B16 【讲解】 框架打印接口。固定形状张量返回的调用打印为 call void，输出地址在 args 中排首项。
        ss << "call " << retType << " @" << funcName << "(";

        for (auto it = args.begin(); it != args.end(); ++it)
        {
            // B16 【讲解】 直接按 args 存放的顺序打印，隐藏 ptr 和各自的首维 i32 也由这份列表体现。
            ss << it->first << " " << it->second;
            if (std::next(it) != args.end()) ss << ", ";
        }
        ss << ")" << getComment();
        return ss.str();
    }

    std::string RetInst::toString() const
    {
        std::stringstream ss;
        ss << "ret " << rt;
        if (res) ss << " " << res;
        ss << getComment();
        return ss.str();
    }

    std::string FuncDeclInst::toString() const
    {
        std::stringstream ss;
        ss << "declare " << retType << " @" << funcName << "(";
        for (auto it = argTypes.begin(); it != argTypes.end(); ++it)
        {
            ss << *it;
            if (std::next(it) != argTypes.end()) ss << ", ";
        }
        if (isVarArg) ss << ", ...";
        ss << ")" << getComment();
        return ss.str();
    }

    std::string FuncDefInst::toString() const
    {
        std::stringstream ss;
        ss << "define " << retType << " @" << funcName << "(";

        for (auto it = argRegs.begin(); it != argRegs.end(); ++it)
        {
            ss << it->first << " " << it->second;
            if (std::next(it) != argRegs.end()) ss << ", ";
        }
        ss << ")" << getComment();
        return ss.str();
    }

    std::string GEPInst::toString() const
    {
        std::stringstream ss;
        ss << res << " = getelementptr ";
        // B09 【讲解】 框架打印接口。dims 为空时以 dt 打印标量源类型，有静态尾维或完整形状时拼嵌套类型。
        if (dims.empty())
            ss << dt;
        else
        {
            for (int dim : dims) ss << "[" << dim << " x ";
            ss << dt << std::string(dims.size(), ']');
        }

        // B09 【讲解】 框架打印接口。先打印基址的 ptr，再按给定 idxType 依次打印所有下标。
        ss << ", ptr " << basePtr;
        for (auto& idx : idxs) ss << ", " << idxType << " " << idx;
        ss << getComment();
        return ss.str();
    }

    std::string SI2FPInst::toString() const
    {
        std::stringstream ss;
        ss << dest << " = sitofp i32 " << src << " to float" << getComment();
        return ss.str();
    }

    std::string FP2SIInst::toString() const
    {
        std::stringstream ss;
        ss << dest << " = fptosi float " << src << " to i32" << getComment();
        return ss.str();
    }

    std::string ZextInst::toString() const
    {
        std::stringstream ss;
        ss << dest << " = zext " << from << " " << src << " to " << to << getComment();
        return ss.str();
    }

    std::string PhiInst::toString() const
    {
        std::stringstream ss;
        ss << res << " = phi " << dt << " ";

        for (auto it = incomingVals.begin(); it != incomingVals.end(); ++it)
        {
            ss << "[ " << it->second << ", " << it->first << " ]";
            if (std::next(it) != incomingVals.end()) ss << ", ";
        }
        ss << getComment();
        return ss.str();
    }
}  // namespace ME
