#include <middleend/visitor/codegen/ast_codegen.h>

namespace ME
{
    void ASTCodeGen::visit(FE::AST::ExprStmt& node, Module* m)
    {
        if (!node.expr) return;
        // B07 【讲解】 框架已有的 ExprStmt 按内容分派。完成表达式的副作用即可，语句本身不消费结果。
        apply(*this, *node.expr, m);
    }

    void ASTCodeGen::visit(FE::AST::FuncDeclStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成函数定义 IR（形参、入口/结束基本块、返回补丁）
        // 设置函数返回类型与参数寄存器，创建基本块骨架，并生成函数体
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement FuncDeclStmt IR generation");

        /* B16 【讲解】
         * B16 形参登记分两遍。第一遍为 LLVM 传入值或地址分配编号并按顺序写 argRegs。第二遍给源码名字登记地址，标量需要自己的存储槽。
         * B16 固定形状张量返回在最前面放一个隐藏 ptr。张量形参自己的 ptr 后面再跟它的 i32 实际首维，和 CallExpr 对齐。
         */
        // B16 【讲解】 retDimsKnown 告诉代码生成器返回形状已经固定，按张量写回协议生成。
        const bool returnsTensor = node.retDimsKnown;
        // B16 【讲解】 将张量返回的 LLVM 签名设为 void。普通函数的 retType 由前端类型映射得到。
        const auto retType = returnsTensor ? DataType::VOID : convert(node.retType);
        // B07 【讲解】 用返回类型及 Entry 的名字构造函数头。
        auto* def = new FuncDefInst(retType, node.entry->getName());
        // B07 【讲解】 Function 持有函数头，也将持有本函数产生的所有基本块。
        auto* function = new Function(def);
        // B07 【讲解】 将寄存器分配器、建块和块查询切到新函数。
        enterFunc(function);
        // B07 【讲解】 第一次 createBlock() 生成编号 0 的入口并登记，enterBlock 将插入点置于入口。
        enterBlock(createBlock());
        // B07 【讲解】 建立参数的名字作用域。函数体中的 BlockStmt 还会建立它自己的局部层。
        name2reg.enterScope();
        // B07 【讲解】 地址编号每个函数重新分配，所以清空上一个函数登记的属性。
        reg2attr.clear();

        // B16 【讲解】 清空旧函数的地址编号到动态长度的映射。
        tensorFirstDims.clear();
        // B16 【讲解】 缺省关闭写回路径，避免无张量返回的函数误用旧地址。
        tensorReturnBuffer = 0;
        // B16 【讲解】 仅固定形状张量返回的函数增加隐藏的输出形参。
        if (returnsTensor)
        {
            // B16 【讲解】 为调用者传来的缓冲区指针分配传入参数编号。
            tensorReturnBuffer = getNewRegId();
            // B16 【讲解】 先追加 ptr，此时还没有普通源码形参，所以它位于参数列表首项。
            def->argRegs.emplace_back(DataType::PTR, getRegOperand(tensorReturnBuffer));
        }

        // B07 【讲解】 保存 AST 参数节点与对应的传入编号。第二遍据此登记真正的存储地址。
        std::vector<std::pair<FE::AST::ParamDeclarator*, size_t>> parameters;
        // B07 【讲解】 空形参列表无需执行普通形参登记。
        if (node.params)
        {
            // B07 【讲解】 按源码形参顺序遍历，保持与函数调用端的参数顺序一致。
            for (auto* param : *node.params)
            {
                // B07 【讲解】 varAttr 由语义访问器填充，包含类型、完整形状和是否按地址传递。
                const auto& attr = param->varAttr;
                // B07 【讲解】 数组与张量指针形使用 ptr。其余参数用前端标量类型决定 LLVM 类型。
                const auto type = attr.isPointer ? DataType::PTR : convert(attr.type);
                // B07 【讲解】 预留一个传入值的寄存器编号。
                size_t incoming = getNewRegId();
                // B07 【讲解】 在函数头登记参数类型和编号。IR 打印器从 argRegs 生成 define 的形参列表。
                def->argRegs.emplace_back(type, getRegOperand(incoming));
                // B07 【讲解】 将源码形参和第一个传入操作数配对，供后面建地址映射。
                parameters.emplace_back(param, incoming);
                // B16 【讲解】 张量还需要自己的实际首维，普通数组继续沿用既有 ptr 传参方式。
                if (attr.isTensor)
                {
                    // B16 【讲解】 新的编号表示同一个张量参数随附的 i32 长度。
                    auto* first = getRegOperand(getNewRegId());
                    // B16 【讲解】 紧跟在这一个张量的 ptr 后面追加长度。
                    def->argRegs.emplace_back(DataType::I32, first);
                    // B16 【讲解】 用传入的地址编号查到对应的长度操作数。后续派生地址会继续携带这个长度。
                    tensorFirstDims[incoming] = first;
                }
            }
        }

        /* B07 【讲解】
         * B07 比如 int f(int x,int a[][3])，x 的传入寄存器是值，先写入局部槽。a 的传入寄存器就是地址，后续以 [3 x i32] 为一行来寻址。
         */
        // 指针形参已有地址。标量形参写入入口块的局部存储。
        // B07 【讲解】 此时全部 LLVM 参数编号都已分配，开始逐一给源码名字绑定存储地址。
        for (const auto& [param, incoming] : parameters)
        {
            // B07 【讲解】 再利用同一份语义属性决定是否需要创建局部槽。
            const auto& attr = param->varAttr;
            // B07 【讲解】 指针参数可直接采用传入编号作为地址。
            size_t address = incoming;
            // B07 【讲解】 标量参数需要有一个可取址、可写的局部对象。
            if (!attr.isPointer)
            {
                // B07 【讲解】 把参数的前端标量类型映射到 LLVM 标量类型。
                const auto type = convert(attr.type);
                // B07 【讲解】 在入口分配该参数自己的槽，地址编号和传入值编号各自独立。
                address = newEntryAlloca(type);
                // B07 【讲解】 把传入的标量值写入入口的局部槽。store 的目标为刚得到的地址。
                insert(createStoreInst(type, incoming, getRegOperand(address)));
            }
            // B07 【讲解】 以后读写形参时，通过 param->entry 查到这个地址。
            name2reg.addSymbol(param->entry, address);
            // B07 【讲解】 给地址记录声明类型和形状，getLValueAddress 可以查明 GEP 布局。
            reg2attr[address] = attr;
        }

        // B07 【讲解】 body 可能是一整个 BlockStmt。apply 递归生成函数体，并可能切换多个基本块。
        if (node.body) apply(*this, *node.body, m);
        // 函数收尾时封闭空出口和其它未终止的基本块。
        /* B07 【讲解】
         * B07 封口之前可能已有 ret 或 br，也可能出现空汇合块。逐个检查并给缺少终结指令的块补该 LLVM 返回类型的默认 ret。
         */
        // B07 【讲解】 遍历已创建的块，逐一检查最后一条指令。
        for (const auto& [label, block] : function->blocks)
        {
            // B07 【讲解】 把当前插入点挪到待检查的块，这样后面的 insert 就写入该块。
            enterBlock(block);
            // B07 【讲解】 已有 br 或 ret 的块保留原终结指令。
            if (currentBlockTerminated()) continue;
            // B07 【讲解】 void LLVM 函数包括使用隐藏写回指针的张量函数。
            if (retType == DataType::VOID)
                // B07 【讲解】 无参重载生成 ret void，以它终结当前块。
                insert(createRetInst());
            // B07 【讲解】 非 void 中单独处理浮点类型，返回字面量类型要匹配函数头。
            else if (retType == DataType::F32)
                // B07 【讲解】 传 float 立即数 0.0f 得到浮点 ret。
                insert(createRetInst(0.0f));
            else
                // B07 【讲解】 其他这里生成的标量返回用 i32 0 补齐块终结。
                insert(createRetInst(0));
        }
        // B07 【讲解】 退出函数形参的名字作用域。
        name2reg.exitScope();
        // B07 【讲解】 清空当前块的构建位置。
        exitBlock();
        // B07 【讲解】 清空当前函数指针。下一个函数会重新初始化这些状态。
        exitFunc();
        // B07 【讲解】 将已完整填好的 Function 加入模块，IRPrinter 可按定义与基本块顺序打印。
        m->functions.push_back(function);
    }

    void ASTCodeGen::visit(FE::AST::VarDeclStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成变量声明语句 IR（局部变量分配、初始化）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement VarDeclStmt IR generation");

        // B07 【讲解】 没有 VarDeclaration 子节点时没有对象需要分配。
        if (!node.decl) return;
        // B07 【讲解】 将 VarDeclStmt 中的实际声明树交给 decl_codegen.cpp 的访问器。
        apply(*this, *node.decl, m);
    }

    void ASTCodeGen::visit(FE::AST::BlockStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成语句块 IR（作用域管理，顺序生成子语句）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement BlockStmt IR generation");

        // B07 【讲解】 空的语句列表直接返回。
        if (!node.stmts) return;
        // B07 【讲解】 新建这一对花括号自己的名字作用域，内层名字可遮蔽外层。
        name2reg.enterScope();
        // B07 【讲解】 按源码顺序生成每条语句。提前终结的块由下方逻辑处理。
        for (auto* stmt : *node.stmts)
        {
            // B07 【讲解】 语句列表里的空指针没有 AST 节点可派发，继续下一项。
            if (!stmt) continue;
            // B07 【讲解】 若上一条已经让块终结，给后续 AST 另开独立块，避免在 ret 或 br 后追加指令。
            if (currentBlockTerminated()) enterBlock(createBlock());
            // B07 【讲解】 派发当前语句。访问过程允许自行创建块或进入更深的作用域。
            apply(*this, *stmt, m);
        }
        // B07 【讲解】 本块处理完成，恢复外层名字映射。
        name2reg.exitScope();
    }

    void ASTCodeGen::visit(FE::AST::ReturnStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成 return 语句 IR（可选返回值与类型转换）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement ReturnStmt IR generation");

        /* B07 【讲解】
         * B07 AST 通过 retExpr 表示源码里有没有返回表达式。标量返回把值放在 ret 上，B16 的张量返回把元素写进约定地址。
         */
        // B07 【讲解】 retExpr 为空对应源码的 return;。
        if (!node.retExpr)
        {
            // B07 【讲解】 无值的 return 生成 ret void，并终结当前插入块。
            insert(createRetInst());
            // B07 【讲解】 这条返回处理完毕，离开访问函数。
            return;
        }

        // B07 【讲解】 解引用 return 持有的表达式节点。
        auto& expr = *node.retExpr;
        // B07 【讲解】 先在当前执行路径生成返回表达式，得到值或张量地址编号。
        size_t value = genExpr(expr, m);
        // B16 【讲解】 函数头登记过隐藏输出地址时，从此处进入写回流程。
        if (tensorReturnBuffer)
        {
            // B16 【讲解】 取表达式的已检查返回形状。前端已将其与本函数的固定返回形状对齐。
            const auto& dims = expr.attr.val.value.dims;
            // B16 【讲解】 emitTensorAssign 以隐藏缓冲区为目标、表达式结果地址为源，使用相同元素类型复制。
            emitTensorAssign(tensorReturnBuffer, value, convert(expr.attr.val.value.type),
                // B16 【讲解】 两侧的已知形状一致，函数把同一份 dims 传给复制器的目标与源形状参数。
                dims, dims);
            // B16 【讲解】 写回完成后在复制的出口块追加 ret void，和 LLVM 函数头的 void 返回一致。
            insert(createRetInst());
            // B16 【讲解】 结束张量返回路径。
            return;
        }
        // B07 【讲解】 标量路径使用当前函数定义的 LLVM 返回类型决定后续转换。
        const auto retType = curFunc->funcDef->retType;
        // B07 【讲解】 将表达式的实际类型转换为签名要求的类型，有需要就在当前块追加转换。
        value = castReg(value, convert(expr.attr.val.value.type), retType);
        // B07 【讲解】 用转换后的寄存器生成带值 ret。
        insert(createRetInst(retType, value));
    }

    void ASTCodeGen::visit(FE::AST::WhileStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成 while 循环 IR（条件块、循环体与结束块、循环标签）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement WhileStmt IR generation");

        /* B08 【讲解】
         * B08 while 的正常循环边为 cond → body → cond。条件假或 break 前往 end。栈顶的 continue 目的地就是 cond。
         */
        // B08 【讲解】 分配条件块。首次进入循环和每次回到循环都经过它。
        Block* condBB = createBlock();
        // B08 【讲解】 分配循环体的入口，条件真时会转入。
        Block* bodyBB = createBlock();
        // B08 【讲解】 分配循环出口，条件假与 break 都可到达。
        Block* endBB  = createBlock();

        // B08 【讲解】 在此前所在的块写 br，把前序代码连向首次条件检查。
        insert(createBranchInst(condBB->blockId));
        // B08 【讲解】 将插入点切到 condBB，开始写条件相关指令。
        enterBlock(condBB);
        // B08 【讲解】 检查 WhileStmt 是否有 cond 子节点。
        if (node.cond)
            // B08 【讲解】 将真目标设为 body、假目标设为 end，条件访问器负责短路过程。
            emitCond(*node.cond, bodyBB->blockId, endBB->blockId, m);
        else
            // B08 【讲解】 条件节点为空时沿框架的兜底路径直接进入循环体。
            insert(createBranchInst(bodyBB->blockId));

        // B08 【讲解】 将接下来的语句写入循环体起始块。
        enterBlock(bodyBB);
        // B08 【讲解】 压入本层的 continue、break 目标。嵌套循环里只读栈顶。
        loopStack.push_back({condBB->blockId, endBB->blockId});
        // B08 【讲解】 派发循环体。内层 if 等语句可能改变生成结束时的 curBlock。
        if (node.body) apply(*this, *node.body, m);
        // B08 【讲解】 本层循环体的语句已处理，恢复外层的跳转目标。
        loopStack.pop_back();
        // B08 【讲解】 若循环体实际尾块还可顺序执行，连回 cond 做下一次检查。
        if (!currentBlockTerminated()) insert(createBranchInst(condBB->blockId));

        // B08 【讲解】 后续源码写入循环出口块。
        enterBlock(endBB);
    }

    void ASTCodeGen::visit(FE::AST::IfStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成 if/else IR（then/else/end 基本块与条件分支）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement IfStmt IR generation");

        /* B08 【讲解】
         * B08 if 先确定三个概念上的目的地。没有 else 子树时，条件假直接到 end。每个实际分支只有能顺序落下去时才手动连 end。
         */
        // B08 【讲解】 为条件成立的路径创建 then 块。
        Block* thenBB = createBlock();
        // B08 【讲解】 只有源码 AST 中存在 else 才创建对应块。
        Block* elseBB = node.elseStmt ? createBlock() : nullptr;
        // B08 【讲解】 为正常汇合和后续语句创建 end。
        Block* endBB  = createBlock();
        // B08 【讲解】 明确条件为假时要连到实际 else，或直接到 end。
        Block* falseBB = elseBB ? elseBB : endBB;

        // B08 【讲解】 从 IfStmt 取出已通过语义检查的条件子树。
        if (node.cond)
            // B08 【讲解】 把两个目的块交给 emitCond。短路关系由条件访问器展开。
            emitCond(*node.cond, thenBB->blockId, falseBB->blockId, m);
        else
            // B08 【讲解】 空条件的兜底为直接进入 then。
            insert(createBranchInst(thenBB->blockId));

        // B08 【讲解】 让 then 子树从 thenBB 开始追加指令。
        enterBlock(thenBB);
        // B08 【讲解】 递归处理 then 语句，其中的块有自己的作用域。
        if (node.thenStmt) apply(*this, *node.thenStmt, m);
        // B08 【讲解】 then 子树的尾块若未被 return 或跳转终结，连到汇合块。
        if (!currentBlockTerminated()) insert(createBranchInst(endBB->blockId));

        // B08 【讲解】 只有 else 块已创建时才进入假分支生成。
        if (elseBB)
        {
            // B08 【讲解】 把插入点置为 elseBB，先前的条件 br 已负责运行时连边。
            curBlock = elseBB;
            // B08 【讲解】 生成 else 子树的 IR，当前块可能已推进到它的内部块。
            apply(*this, *node.elseStmt, m);
            // B08 【讲解】 从 else 子树的实际尾块在需要时连到 end。
            if (!currentBlockTerminated()) insert(createBranchInst(endBB->blockId));
        }
        // B08 【讲解】 让 if 之后的代码生成到共同出口。
        enterBlock(endBB);
    }

    void ASTCodeGen::visit(FE::AST::BreakStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成 break 的无条件跳转至循环结束块
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement BreakStmt IR generation");

        (void)node;
        (void)m;
        // B08 【讲解】 break 的合法性由前端先检查。空循环栈是中端的内部防御。
        if (loopStack.empty()) ERROR("break outside loop");
        // B08 【讲解】 second 是本层循环出口，插入无条件 br 结束该语句所在块。
        insert(createBranchInst(loopStack.back().second));
    }

    void ASTCodeGen::visit(FE::AST::ContinueStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成 continue 的无条件跳转至循环步进/条件块
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement ContinueStmt IR generation");

        (void)node;
        (void)m;
        // B08 【讲解】 continue 同样需要有效的本层循环上下文。
        if (loopStack.empty()) ERROR("continue outside loop");
        // B08 【讲解】 first 是 continue 的目标。while 去 cond，for 去 step。
        insert(createBranchInst(loopStack.back().first));
    }

    void ASTCodeGen::visit(FE::AST::ForStmt& node, Module* m)
    {
        // TODO(Lab 3-2): 生成 for 循环 IR（init/cond/body/step 基本块与循环标签）
        // (void)node;
        // (void)m;
        // TODO("Lab3-2: Implement ForStmt IR generation");

        /* B08 【讲解】
         * B08 for 的执行路线是 init → cond → body → step → cond。continue 用 step，break 用 end。其初始化声明要覆盖整段语句的作用域。
         */
        // B08 【讲解】 for 的 init 可以声明局部名，整段循环共享这层映射。
        name2reg.enterScope();
        // B08 【讲解】 在分支进入 cond 前执行初始化语句，只走这一次。
        if (node.init) apply(*this, *node.init, m);

        // B08 【讲解】 条件块负责每轮的进入判定。
        Block* condBB = createBlock();
        // B08 【讲解】 条件为真时进入循环体。
        Block* bodyBB = createBlock();
        // B08 【讲解】 步进块同时接正常结束的循环体和 continue。
        Block* stepBB = createBlock();
        // B08 【讲解】 条件假和 break 的目标为这个循环出口。
        Block* endBB  = createBlock();

        // B08 【讲解】 将初始化结束后的实际当前块连到 cond。
        insert(createBranchInst(condBB->blockId));

        // B08 【讲解】 将插入点置于条件块。
        enterBlock(condBB);
        // B08 【讲解】 检查源码是否省略了 for 的条件。
        if (node.cond)
            // B08 【讲解】 有条件时，真到 body，假到 end，并保留逻辑运算符的短路。
            emitCond(*node.cond, bodyBB->blockId, endBB->blockId, m);
        else
            // B08 【讲解】 for(;;) 这类无条件循环直接连 body。
            insert(createBranchInst(bodyBB->blockId));

        // B08 【讲解】 开始写循环体基本块。
        enterBlock(bodyBB);
        // B08 【讲解】 将 step 和 end 压给本层循环，continue 会先执行步进。
        loopStack.push_back({stepBB->blockId, endBB->blockId});
        // B08 【讲解】 派发循环体并生成其中的声明、控制流和表达式。
        if (node.body) apply(*this, *node.body, m);
        // B08 【讲解】 循环体扫描完成即可恢复外层的循环目标。
        loopStack.pop_back();
        // B08 【讲解】 从可继续执行的循环体尾块进入 step。
        if (!currentBlockTerminated()) insert(createBranchInst(stepBB->blockId));

        // B08 【讲解】 切换到步进块以生成循环的更新动作。
        enterBlock(stepBB);
        // B08 【讲解】 有 step 子节点就执行其副作用，例如 i=i+1。
        if (node.step) apply(*this, *node.step, m);
        // B08 【讲解】 只有步进生成后的块仍未终结时才补回 cond 的边。
        if (!currentBlockTerminated()) insert(createBranchInst(condBB->blockId));

        // B08 【讲解】 循环外的下一条语句写入 endBB。
        enterBlock(endBB);
        // B08 【讲解】 恢复进入 for 前的名字作用域，结束 init 声明的可见期。
        name2reg.exitScope();
    }
}  // namespace ME
