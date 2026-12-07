#include <middleend/visitor/codegen/ast_codegen.h>
#include <debug.h>
// B11 【讲解】 numeric 提供 std::accumulate，用来连乘维度得到聚合的标量元素总数。
#include <numeric>

namespace ME
{
    /* B07 【讲解】
     * B07 四个独立访问器沿用框架的错误出口。下面的 VarDeclaration 直接遍历声明器，处理其 init 和 varAttr。形参由函数访问器登记。
     */
    void ASTCodeGen::visit(FE::AST::Initializer& node, Module* m)
    {
        (void)m;
        ERROR("Initializer should not appear here, at line %d", node.line_num);
    }
    void ASTCodeGen::visit(FE::AST::InitializerList& node, Module* m)
    {
        (void)m;
        ERROR("InitializerList should not appear here, at line %d", node.line_num);
    }
    void ASTCodeGen::visit(FE::AST::VarDeclarator& node, Module* m)
    {
        (void)m;
        ERROR("VarDeclarator should not appear here, at line %d", node.line_num);
    }
    void ASTCodeGen::visit(FE::AST::ParamDeclarator& node, Module* m)
    {
        (void)m;
        ERROR("ParamDeclarator should not appear here, at line %d", node.line_num);
    }

    void ASTCodeGen::visit(FE::AST::VarDeclaration& node, Module* m)
    {
        // TODO(Lab 3-2): 生成变量声明 IR（alloca、数组零初始化、可选初始化表达式）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement VarDeclaration IR generation");

        /* B07 【讲解】
         * B07 先按每个声明器准备对象，然后分派标量初值、张量表达式初值或聚合列表。分配在入口块，写入在声明实际执行的路径。
         * B11 用 int a[2][3]={{1},{2}}; 顺着源代码读。GEP 先取 a 的首元素地址，清零 6 项，再在偏移 0 和 3 写入两个表达式的结果。偏移由前端记录。
         */
        // B07 【讲解】 声明列表不存在时直接结束访问，没有对象要生成。
        if (!node.decls) return;
        // B07 【讲解】 逐个处理 VarDeclarator。int a=1,b=a; 中，处理 b 前已经登记并生成了 a 的初值。
        for (auto* decl : *node.decls)
        {
            // B07 【讲解】 从声明器保存的左值取 Entry。这个节点描述对象声明，后面用 Entry 建立存储映射。
            auto* lval = static_cast<FE::AST::LeftValExpr*>(decl->lval);
            // B07 【讲解】 读取语义检查产生的对象属性，其中包含完整形状和初值处理结果。
            const auto& attr = decl->varAttr;
            // B07 【讲解】 将维度单独留给 alloca、GEP、初始化偏移和复制。
            const auto& dims = attr.arrayDims;
            // B07 【讲解】 将前端类型映射成 LLVM 标量或元素类型，形状由 dims 携带。
            const auto type = convert(attr.type);
            // B07 【讲解】 固定尺寸的槽由入口块的 alloca 定义，返回编号用于取地址。
            size_t storage = newEntryAlloca(type, dims);
            // B07 【讲解】 给当前作用域加上名字到地址的映射，后续表达式才能找到它。
            name2reg.addSymbol(lval->entry, storage);
            // B07 【讲解】 地址同时关联完整声明属性，方便取址时解释它指向的聚合类型。
            reg2attr[storage] = attr;

            // B07 【讲解】 初值缺省时保留已分配的槽，直接处理下一个声明器。
            if (!decl->init) continue;
            // B07 【讲解】 尝试把初值解释成单个 Initializer。聚合列表使用 InitializerList 和已记录的位置。
            auto* init = dynamic_cast<FE::AST::Initializer*>(decl->init);
            // B07 【讲解】 空 shape 表示标量，执行下面的一次求值和写入。
            if (dims.empty())
            {
                // B07 【讲解】 取出 Initializer 包住的 ExprNode。前端已确保标量初始化可按这个形式读取。
                auto& expr = *init->init_val;
                // B07 【讲解】 genExpr 先生成实际初值，castReg 比较表达式类型与声明类型并完成必要转换。
                size_t value = castReg(genExpr(expr, m), convert(expr.attr.val.value.type), type);
                // B07 【讲解】 以 storage 对应的地址为目标，将转换后的值写入。store 进入初值求值结束后的块。
                insert(createStoreInst(type, value, getRegOperand(storage)));
                // B07 【讲解】 标量已完成写入，本声明器后续的聚合分支可跳过。
                continue;
            }

            // 聚合存储先转成首元素地址。初始化偏移按元素计数。
            /* B11 【讲解】
             * B11 GEP 的源类型是整个静态聚合。外层 0 选当前对象，余下各维使用 0 抵达首元素。后续平面 GEP 从这个标量元素类型出发。
             */
            // B11 【讲解】 预留首元素地址的编号，下一条 GEP 使用它作为结果。
            size_t base = getNewRegId();
            // B11 【讲解】 一份立即数 0 可复用。rank+1 个零依次选中当前聚合和每层的第一个元素。
            std::vector<Operand*> zeros(dims.size() + 1, getImmeI32Operand(0));
            // B11 【讲解】 将完整聚合的类型、地址和全零下标放进 GEP，得到扁平布局的起点。
            insert(createGEP_I32Inst(type, getRegOperand(storage), dims, zeros, base));
            // B14 【讲解】 有单个 Initializer 时走张量表达式分支。当前检查器在此前已判定这种初值适用。
            if (init)
            {
                // 张量表达式直接拷贝到声明分配的存储。
                // B14 【讲解】 解包张量表达式节点，供生成器递归读取。
                auto& expr = *init->init_val;
                // B14 【讲解】 张量表达式留下结果地址。复制循环从这个地址逐项读取。
                size_t value = genExpr(expr, m);
                // B16 【讲解】 将目标已知的完整形状及源表达式实际形状同时传给复制器，供 B16 恢复动态首维。
                emitTensorAssign(base, value, type, dims, expr.attr.val.value.dims);
                // B14 【讲解】 复制分支已完成初始化，继续下一个声明器。
                continue;
            }
            // B16 【讲解】 维度从 1 开始连乘。对 [2,3] 得 6 项，memset 需要由这个元素数换算字节数。
            const auto count = std::accumulate(dims.begin(), dims.end(), 1, std::multiplies<int>());

            // 列表未写到的位置保持为零。显式初值使用语义阶段记录的偏移。
            /* B11 【讲解】
             * B11 形参顺序要和库声明一致。前三项是地址、字节值、字节数，最后一项是 volatile 标志。
             */
            // B11 【讲解】 argList 按顺序保存 LLVM 参数类型及操作数。
            CallInst::argList args = {
                // B11 【讲解】 给清零函数传首元素指针，覆盖从聚合起点开始的连续存储。
                {DataType::PTR, getRegOperand(base)},
                // B11 【讲解】 每个字节写入 0。这里参数类型明确为 i8，数值操作数可复用整数字面量包装。
                {DataType::I8, getImmeI32Operand(0)},
                // B11 【讲解】 四字节一项，传入 i32 字节长度。例子中 6 项产生 24 字节。
                {DataType::I32, getImmeI32Operand(static_cast<int>(4ULL * count))},
                // B11 【讲解】 i1 0 表示这次 memset 的 volatile 标志关闭。
                {DataType::I1, getImmeI32Operand(0)},
            };
            // B11 【讲解】 生成并插入 void 调用，清零发生在显式初值求值之前。
            insert(createCallInst(DataType::VOID, "llvm.memset.p0.i32", args));
            // B11 【讲解】 结构化绑定直接取每一项的行主序元素偏移和原 Initializer 指针。
            for (const auto& [offset, element] : decl->arrayInitElements)
            {
                // B11 【讲解】 读出当前项的表达式。带调用的初值也在这一项的位置求值。
                auto& expr = *element->init_val;
                // B11 【讲解】 求值和转换各执行一次，结果按目标元素类型写入。
                size_t value = castReg(genExpr(expr, m), convert(expr.attr.val.value.type), type);
                // B11 【讲解】 为该显式项的元素地址分配新编号。
                size_t address = getNewRegId();
                // B11 【讲解】 首元素地址已准备好，GEP 源类型用标量 elem，所以 dims 参数传空。
                insert(createGEP_I32Inst(type, getRegOperand(base), {},
                    // B11 【讲解】 此处偏移单位为元素。把前端记录的 offset 包装为 i32 下标，res 使用 address。
                    {getImmeI32Operand(static_cast<int>(offset))}, address));
                // B11 【讲解】 写入这项已经求出的值，其他位置保留清零后的内容。
                insert(createStoreInst(type, value, getRegOperand(address)));
            }
        }
    }
}  // namespace ME
