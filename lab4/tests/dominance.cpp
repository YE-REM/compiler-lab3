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
        DomAnalyzer actual;
        actual.solve(graph, entries, reverse);
        const int count = static_cast<int>(graph.size());
        assert(actual.imm_dom.size() == graph.size());
        assert(actual.dom_tree.size() == graph.size());
        assert(actual.dom_frontier.size() == graph.size());

        Graph successors(count + 1), predecessors(count + 1);
        for (int block = 0; block < count; ++block)
        {
            for (int target : graph[block])
            {
                if (reverse) successors[target].push_back(block);
                else successors[block].push_back(target);
            }
        }
        successors[count] = entries;
        for (int block = 0; block <= count; ++block)
            for (int successor : successors[block]) predecessors[successor].push_back(block);

        std::set<int> reachable{count};
        std::vector<int> work{count};
        while (!work.empty())
        {
            const int block = work.back();
            work.pop_back();
            for (int successor : successors[block])
                if (reachable.insert(successor).second) work.push_back(successor);
        }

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
                if (next == dom[block]) continue;
                dom[block] = std::move(next);
                changed = true;
            }
        } while (changed);

        Graph tree(count);
        for (int block = 0; block < count; ++block)
        {
            int parent = count;
            for (int ancestor : dom[block])
                if (ancestor != block && dom[ancestor].size() > dom[parent].size()) parent = ancestor;
            assert(actual.imm_dom[block] == (parent == count ? -1 : parent));
            if (parent != count) tree[parent].push_back(block);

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
    check({}, {}, false);
    check({{1, 2}, {3}, {3}, {}}, {0}, false);
    check({{1}, {2, 4}, {1, 5}, {1}, {}, {}}, {0}, false);
    check({{1}, {2, 4}, {1, 5}, {2}, {}, {}}, {4, 5}, true);

    std::mt19937 random(2026);
    for (int i = 0; i < 400; ++i)
    {
        const int size = 1 + random() % 12;
        Graph graph(size);
        for (auto& edges : graph)
            for (int target = 0; target < size; ++target)
                if (random() % 7 == 0) edges.push_back(target);
        check(graph, {0}, false);
        check(graph, {0, size - 1}, true);
    }
    std::cout << "Lengauer-Tarjan: idom, tree, and frontier match the set-based oracle on 804 graphs\n";
}
