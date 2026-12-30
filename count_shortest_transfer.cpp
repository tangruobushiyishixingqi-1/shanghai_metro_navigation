#include "metro_data.h"

#include <algorithm>
#include <array>
#include <deque>
#include <limits>

namespace {

bool validate_input(const MetroNetwork& network, const RouteQuery& query,
                    RouteResult& result) {
    const int stationCount = static_cast<int>(network.stations.size());
    const int lineCount = static_cast<int>(network.lines.size());

    if (query.startId < 0 || query.startId >= stationCount ||
        query.endId < 0 || query.endId >= stationCount) {
        result.errorMessage = "起点或终点的站点编号无效。";
        return false;
    }
    if (query.viaId < -1 || query.viaId >= stationCount) {
        result.errorMessage = "途经站编号无效。";
        return false;
    }
    if (network.adj.size() != network.stations.size()) {
        result.errorMessage = "邻接表大小与站点数量不一致。";
        return false;
    }
    for (const auto& edges : network.adj) {
        for (const Edge& edge : edges) {
            if (edge.to < 0 || edge.to >= stationCount ||
                edge.lineId < 0 || edge.lineId >= lineCount) {
                result.errorMessage = "邻接表中存在无效的站点或线路编号。";
                return false;
            }
        }
    }
    return true;
}

struct SearchState {
    int stationId;
    int lineId;
    int passedVia;  // 0：还未经过途经站，1：已经经过或未指定途经站
};

struct QueueEntry {
    SearchState state;
    int cost;
};

}  // namespace

RouteResult count_shortest_transfer(const MetroNetwork& network,
                                    const RouteQuery& query) {
    RouteResult result;
    if (!validate_input(network, query, result)) {
        return result;
    }

    const int stationCount = static_cast<int>(network.stations.size());
    const int lineCount = static_cast<int>(network.lines.size());
    const int noLine = lineCount;  // 起点尚未上车，使用额外的线路状态
    const int infinity = std::numeric_limits<int>::max();

    // dist[站点][当前线路][是否经过途经站]
    using Costs = std::array<int, 2>;
    using Parents = std::array<SearchState, 2>;
    const SearchState invalid = {-1, -1, -1};
    const Costs initialCosts = {{infinity, infinity}};
    const Parents initialParents = {{invalid, invalid}};

    std::vector<std::vector<Costs>> dist(
        stationCount, std::vector<Costs>(lineCount + 1, initialCosts));
    std::vector<std::vector<Parents>> previous(
        stationCount, std::vector<Parents>(lineCount + 1, initialParents));
    std::deque<QueueEntry> pending;

    const int initialPassedVia =
        (query.viaId == -1 || query.startId == query.viaId) ? 1 : 0;
    const SearchState initial = {query.startId, noLine, initialPassedVia};
    dist[initial.stationId][initial.lineId][initial.passedVia] = 0;
    pending.push_front(QueueEntry{initial, 0});

    while (!pending.empty()) {
        const QueueEntry entry = pending.front();
        pending.pop_front();
        const SearchState current = entry.state;

        // 某状态可能被更优路线再次更新，跳过队列中的过期记录。
        if (entry.cost !=
            dist[current.stationId][current.lineId][current.passedVia]) {
            continue;
        }

        if (current.stationId == query.endId && current.passedVia == 1) {
            result.found = true;
            result.transferCount = entry.cost;

            SearchState step = current;
            while (!(step.stationId == initial.stationId &&
                     step.lineId == initial.lineId &&
                     step.passedVia == initial.passedVia)) {
                result.stationIds.push_back(step.stationId);
                result.lineIds.push_back(step.lineId);
                step = previous[step.stationId][step.lineId][step.passedVia];
            }
            result.stationIds.push_back(query.startId);
            std::reverse(result.stationIds.begin(), result.stationIds.end());
            std::reverse(result.lineIds.begin(), result.lineIds.end());
            result.stopCount = static_cast<int>(result.lineIds.size());
            return result;
        }

        for (const Edge& edge : network.adj[current.stationId]) {
            // 第一次上车和继续乘坐同一线路的代价都是 0。
            const int extraTransfer =
                (current.lineId == noLine || current.lineId == edge.lineId)
                    ? 0 : 1;
            const int passedVia =
                (current.passedVia == 1 || edge.to == query.viaId) ? 1 : 0;
            const int nextCost = entry.cost + extraTransfer;

            if (nextCost >= dist[edge.to][edge.lineId][passedVia]) {
                continue;
            }

            dist[edge.to][edge.lineId][passedVia] = nextCost;
            previous[edge.to][edge.lineId][passedVia] = current;

            const SearchState next = {edge.to, edge.lineId, passedVia};
            const QueueEntry nextEntry = {next, nextCost};
            if (extraTransfer == 0) {
                pending.push_front(nextEntry);
            } else {
                pending.push_back(nextEntry);
            }
        }
    }

    result.errorMessage = (query.viaId == -1)
        ? "起点与终点之间没有可达路线。"
        : "没有满足指定途经站条件的可达路线。";
    return result;
}
