#include <dom_analyzer.h>
#include <algorithm>
#include <cassert>
#include <iostream>
#include <iterator>
#include <random>

namespace
{
    using Graph = std::vector<std::vector<int>>;

    // Compute the reference result directly by intersecting predecessor sets to a fixed point.
    void check(const Graph& graph, const std::vector<int>& entries, bool reverse)
    {
        // 被测实现使用 Lengauer–Tarjan。下面另按支配的集合定义求解，避免两边共享同一种实现错误。
        DomAnalyzer actual;
        actual.solve(graph, entries, reverse);
        const int count = static_cast<int>(graph.size());
        // 虚拟源只在求解过程中使用，对外返回的三张表都应只覆盖原图中的块。
        assert(actual.imm_dom.size() == graph.size());
        assert(actual.dom_tree.size() == graph.size());
        assert(actual.dom_frontier.size() == graph.size());

        // 逆向检查先反转每条边，再把指定的出口当作反图入口，后面的集合计算就可以共用。
        Graph successors(count + 1), predecessors(count + 1);
        for (int block = 0; block < count; ++block)
        {
            for (int target : graph[block])
            {
                if (reverse) successors[target].push_back(block);
                else successors[block].push_back(target);
            }
        }
        // 真实块编号为 0 到 count-1。虚拟源 count 连接全部入口，让多入口图也有一个统一的起点。
        successors[count] = entries;
        for (int block = 0; block <= count; ++block)
            for (int successor : successors[block]) predecessors[successor].push_back(block);

        // 从虚拟源标记可达块。一个不可达块即使有边指向汇合点，也没有从入口出发的路径经过它。
        std::set<int> reachable{count};
        std::vector<int> work{count};
        while (!work.empty())
        {
            const int block = work.back();
            work.pop_back();
            for (int successor : successors[block])
                if (reachable.insert(successor).second) work.push_back(successor);
        }

        // dom[v] 收集从起点到 v 的每条路径都经过的块。虚拟源只受自身支配，
        // 其余可达块先把所有可达点当作候选，再逐轮排除能被某条路径绕过的点。
        std::vector<std::set<int>> dom(count + 1);
        dom[count] = {count};
        for (int block = 0; block < count; ++block)
            if (reachable.count(block)) dom[block] = reachable;

        bool changed;
        do
        {
            changed = false;
            for (int block = 0; block < count; ++block)
            {
                if (!reachable.count(block)) continue;
                // 对所有可达前驱取交集，只留下走哪一条入边都必经的点，最后补入当前块自身。
                auto next = reachable;
                for (int pred : predecessors[block])
                {
                    if (!reachable.count(pred)) continue;
                    std::set<int> both;
                    std::set_intersection(next.begin(), next.end(), dom[pred].begin(), dom[pred].end(),
                        std::inserter(both, both.end()));
                    next = std::move(both);
                }
                next.insert(block);
                // 回边会让较早处理的块依赖较晚更新的前驱。整轮都没有集合改变时才算收敛。
                if (next == dom[block]) continue;
                dom[block] = std::move(next);
                changed = true;
            }
        } while (changed);

        Graph tree(count);
        for (int block = 0; block < count; ++block)
        {
            // 一个可达块的严格支配者沿树根到父节点排成链。越靠近该块，自身的支配者集合越大。
            // 找不到真实父节点时保留虚拟源编号，对外对应 -1，不把这条边加入真实支配树。
            int parent = count;
            for (int ancestor : dom[block])
                if (ancestor != block && dom[ancestor].size() > dom[parent].size()) parent = ancestor;
            assert(actual.imm_dom[block] == (parent == count ? -1 : parent));
            if (parent != count) tree[parent].push_back(block);

            // 枚举边界候选 y。若当前块支配 y 的某个前驱，却不严格支配 y，则 y 属于它的支配边界。
            // 这里允许 y 等于当前块，因此循环头经过回边可以出现在自己的边界中。
            std::set<int> frontier;
            for (int successor = 0; successor < count; ++successor)
            {
                if (!reachable.count(successor)) continue;
                if (block != successor && dom[successor].count(block)) continue;
                for (int pred : predecessors[successor])
                    if (dom[pred].count(block)) frontier.insert(successor);
            }
            assert(actual.dom_frontier[block] == frontier);
        }
        assert(actual.dom_tree == tree);
    }
}

int main()
{
    // 四个固定用例依次覆盖空图、菱形分支、带不可达前驱的循环，以及从两个出口反向遍历的图。
    check({}, {}, false);
    // 0 分叉到 1 和 2，再汇合于 3。3 的直接支配者为 0，且 3 同时属于 1 和 2 的支配边界。
    check({{1, 2}, {3}, {3}, {}}, {0}, false);
    check({{1}, {2, 4}, {1, 5}, {1}, {}, {}}, {0}, false);
    check({{1}, {2, 4}, {1, 5}, {2}, {}, {}}, {4, 5}, true);

    // 固定种子便于重现出错的图。每个有序点对都可能连边，因此会遇到自环、回边和不连通的块。
    std::mt19937 random(2026);
    for (int i = 0; i < 400; ++i)
    {
        const int size = 1 + random() % 12;
        Graph graph(size);
        for (auto& edges : graph)
            for (int target = 0; target < size; ++target)
                if (random() % 7 == 0) edges.push_back(target);
        // 每张随机图各做一次正向和逆向检查。加上固定用例，合计 4 + 400 × 2 = 804 次求解对照。
        check(graph, {0}, false);
        check(graph, {0, size - 1}, true);
    }
    std::cout << "Lengauer-Tarjan: idom, tree, and frontier match the set-based oracle on 804 graphs\n";
}
