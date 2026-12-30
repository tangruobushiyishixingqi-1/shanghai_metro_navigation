#include "metro_data.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <queue>
#include <set>
#include <utility>

namespace {

using Score = std::pair<int, int>;
using BlockedEdges = std::set<std::pair<int, int>>;
const int infinity = std::numeric_limits<int>::max() / 4;
const Score unreachable(infinity, infinity);

struct Candidate {
    // 节点 = 站号 * 2 + 是否经过途经站。允许在经过途经站前后折返。
    std::vector<int> nodes;
    RouteResult route;
    Score score;
};

struct CandidateLess {
    bool operator()(const Candidate& a, const Candidate& b) const {
        if (a.score != b.score) return a.score < b.score;
        return a.nodes < b.nodes;
    }
};

Score advance(Score score, bool changeLine, RouteSortMethod method) {
    if (method == RouteSortMethod::FewestStations) {
        return Score(score.first + 1, score.second + changeLine);
    }
    return Score(score.first + changeLine, score.second + 1);
}

int next_node(int node, int stationId, const RouteQuery& query) {
    return stationId * 2 + ((node % 2 != 0 || stationId == query.viaId) ? 1 : 0);
}

bool validate(const MetroNetwork& network, const RouteQuery& query,
              RouteSortMethod method, int maxRoutes, std::string& error) {
    const std::size_t n = network.stations.size(), lines = network.lines.size();
    if (maxRoutes <= 0 || (method != RouteSortMethod::FewestStations &&
                          method != RouteSortMethod::FewestTransfers)) {
        error = "候选数量或查询方式无效。";
        return false;
    }
    if (lines >= static_cast<std::size_t>(infinity) ||
        n > static_cast<std::size_t>(infinity) / 2 / (lines + 1)) {
        error = "网络规模超出可处理的编号范围。";
        return false;
    }
    const auto validStation = [n](int id) {
        return id >= 0 && static_cast<std::size_t>(id) < n;
    };
    if (!validStation(query.startId) || !validStation(query.endId) ||
        (query.viaId != -1 && !validStation(query.viaId))) {
        error = "起点、终点或途经站编号无效。";
        return false;
    }
    if (network.adj.size() != n) {
        error = "邻接表大小与站点数量不一致。";
        return false;
    }
    for (const auto& edges : network.adj) {
        for (const Edge& edge : edges) {
            if (!validStation(edge.to) || edge.lineId < 0 ||
                static_cast<std::size_t>(edge.lineId) >= lines) {
                error = "邻接表包含无效的站点或线路编号。";
                return false;
            }
        }
    }
    return true;
}

// 给定站点前缀，求满足限制的最优完整路线。
// 前缀先做线路动态规划，再以所有可达的到达线路作为 Dijkstra 的初始状态。
// 这样改变后半段路线时，前半段也能选择合适的线路，避免人为增加换乘。
Candidate shortest_with_prefix(const MetroNetwork& network, const RouteQuery& query,
                               RouteSortMethod method, const std::vector<int>& root,
                               const std::set<int>& blockedNodes,
                               const BlockedEdges& blockedEdges) {
    Candidate candidate;
    const int slots = static_cast<int>(network.lines.size()) + 1;
    const int noLine = slots - 1;
    std::vector<std::vector<Score>> prefix(root.size(), std::vector<Score>(slots, unreachable));
    std::vector<std::vector<int>> prefixParent(root.size(), std::vector<int>(slots, -1));
    prefix[0][noLine] = Score(0, 0);
    for (std::size_t i = 1; i < root.size(); ++i) {
        for (int last = 0; last < slots; ++last) {
            if (prefix[i - 1][last] == unreachable) continue;
            for (const Edge& edge : network.adj[root[i - 1] / 2]) {
                if (next_node(root[i - 1], edge.to, query) != root[i]) continue;
                const Score score = advance(prefix[i - 1][last],
                    last != noLine && last != edge.lineId, method);
                if (score < prefix[i][edge.lineId]) {
                    prefix[i][edge.lineId] = score;
                    prefixParent[i][edge.lineId] = last;
                }
            }
        }
    }

    const int states = static_cast<int>(network.stations.size()) * 2 * slots;
    std::vector<Score> dist(states, unreachable);
    std::vector<int> previous(states, -1);
    using Entry = std::pair<Score, int>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> pending;
    for (int last = 0; last < slots; ++last) {
        if (prefix.back()[last] == unreachable) continue;
        const int state = root.back() * slots + last;
        dist[state] = prefix.back()[last];
        pending.emplace(dist[state], state);
    }

    int goal = -1;
    while (!pending.empty()) {
        const Entry entry = pending.top();
        pending.pop();
        const int state = entry.second;
        if (entry.first != dist[state]) continue;
        const int node = state / slots, last = state % slots;
        if (node == query.endId * 2 + 1) {
            goal = state;
            break;
        }
        for (const Edge& edge : network.adj[node / 2]) {
            const int nextNode = next_node(node, edge.to, query);
            if (blockedNodes.count(nextNode) || blockedEdges.count(std::make_pair(node, nextNode))) continue;
            const int nextState = nextNode * slots + edge.lineId;
            const Score score = advance(entry.first, last != noLine && last != edge.lineId, method);
            if (score < dist[nextState]) {
                dist[nextState] = score;
                previous[nextState] = state;
                pending.emplace(score, nextState);
            }
        }
    }
    if (goal == -1) return candidate;

    std::vector<int> tailNodes, tailLines;
    int state = goal;
    while (previous[state] != -1) {
        tailNodes.push_back(state / slots);
        tailLines.push_back(state % slots);
        state = previous[state];
    }
    std::reverse(tailNodes.begin(), tailNodes.end());
    std::reverse(tailLines.begin(), tailLines.end());
    std::vector<int> rootLines;
    int last = state % slots;
    for (std::size_t i = root.size() - 1; i > 0; --i) {
        rootLines.push_back(last);
        last = prefixParent[i][last];
    }
    std::reverse(rootLines.begin(), rootLines.end());
    candidate.nodes = root;
    candidate.nodes.insert(candidate.nodes.end(), tailNodes.begin(), tailNodes.end());
    candidate.route.lineIds = std::move(rootLines);
    candidate.route.lineIds.insert(candidate.route.lineIds.end(), tailLines.begin(), tailLines.end());
    for (int node : candidate.nodes) candidate.route.stationIds.push_back(node / 2);
    candidate.route.found = true;
    candidate.route.stopCount = static_cast<int>(candidate.route.lineIds.size());
    for (std::size_t i = 1; i < candidate.route.lineIds.size(); ++i) {
        if (candidate.route.lineIds[i] != candidate.route.lineIds[i - 1]) ++candidate.route.transferCount;
    }
    candidate.score = dist[goal];
    return candidate;
}

}  // namespace

std::vector<RouteResult> find_route_options(const MetroNetwork& network,
    const RouteQuery& query, RouteSortMethod method, std::string& error, int maxRoutes) {
    error.clear();
    if (!validate(network, query, method, maxRoutes, error)) return {};
    maxRoutes = std::min(maxRoutes, 5);
    const int start = query.startId * 2 +
        ((query.viaId == -1 || query.startId == query.viaId) ? 1 : 0);
    Candidate first = shortest_with_prefix(network, query, method, {start}, {}, {});
    if (!first.route.found) {
        error = query.viaId == -1 ? "起点与终点之间没有可达路线。"
                                 : "没有满足指定途经站条件的可达路线。";
        return {};
    }

    // Yen 分支枚举：固定前缀并依次禁止已选路线的下一条边，生成不同站点路径。
    // 候选池按两个指标排序；相同站点路径只保留其最优线路分配。
    std::vector<Candidate> selected;
    selected.push_back(std::move(first));
    std::set<Candidate, CandidateLess> pool;
    std::set<std::vector<int>> seen;
    seen.insert(selected.front().nodes);
    while (static_cast<int>(selected.size()) < maxRoutes) {
        const std::vector<int> nodes = selected.back().nodes;
        for (std::size_t i = 0; i + 1 < nodes.size(); ++i) {
            const std::vector<int> root(nodes.begin(), nodes.begin() + i + 1);
            const std::set<int> blockedNodes(root.begin(), root.end() - 1);
            BlockedEdges blockedEdges;
            for (const Candidate& route : selected) {
                if (route.nodes.size() > i + 1 &&
                    std::equal(root.begin(), root.end(), route.nodes.begin())) {
                    blockedEdges.emplace(route.nodes[i], route.nodes[i + 1]);
                }
            }
            Candidate candidate = shortest_with_prefix(network, query, method, root,
                                                        blockedNodes, blockedEdges);
            if (candidate.route.found && seen.insert(candidate.nodes).second) {
                pool.insert(std::move(candidate));
            }
        }
        if (pool.empty()) break;
        selected.push_back(*pool.begin());
        pool.erase(pool.begin());
    }
    std::vector<RouteResult> result;
    for (Candidate& candidate : selected) result.push_back(std::move(candidate.route));
    return result;
}
