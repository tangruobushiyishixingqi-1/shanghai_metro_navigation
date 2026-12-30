#include "metro_data.h"

#include <algorithm>
#include <queue>

namespace {

// 检查查询编号和邻接表，避免搜索时访问越界。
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

// 根据最终乘车线路重新计数，包含途经站处可能发生的换乘。
void update_counts(RouteResult& result) {
    result.stopCount = static_cast<int>(result.lineIds.size());
    result.transferCount = 0;
    for (std::size_t i = 1; i < result.lineIds.size(); ++i) {
        if (result.lineIds[i] != result.lineIds[i - 1]) {
            ++result.transferCount;
        }
    }
}

// 单次 BFS：每条边表示乘坐一个站间区间。
RouteResult find_station_path(const MetroNetwork& network,
                              int startId, int endId) {
    RouteResult result;
    std::vector<int> prevStation(network.stations.size(), -1);
    std::vector<int> prevLine(network.stations.size(), -1);
    std::queue<int> pending;

    prevStation[startId] = startId;
    pending.push(startId);

    while (!pending.empty() && prevStation[endId] == -1) {
        const int current = pending.front();
        pending.pop();

        for (const Edge& edge : network.adj[current]) {
            if (prevStation[edge.to] != -1) {
                continue;
            }
            prevStation[edge.to] = current;
            prevLine[edge.to] = edge.lineId;
            pending.push(edge.to);
        }
    }

    if (prevStation[endId] == -1) {
        result.errorMessage = "起点与终点之间没有可达路线。";
        return result;
    }

    int current = endId;
    while (current != startId) {
        result.stationIds.push_back(current);
        result.lineIds.push_back(prevLine[current]);
        current = prevStation[current];
    }
    result.stationIds.push_back(startId);
    std::reverse(result.stationIds.begin(), result.stationIds.end());
    std::reverse(result.lineIds.begin(), result.lineIds.end());

    result.found = true;
    update_counts(result);
    return result;
}

}  // namespace

RouteResult count_shortest_stations(const MetroNetwork& network,
                                    const RouteQuery& query) {
    RouteResult result;
    if (!validate_input(network, query, result)) {
        return result;
    }

    if (query.viaId == -1) {
        return find_station_path(network, query.startId, query.endId);
    }

    RouteResult first = find_station_path(network, query.startId, query.viaId);
    if (!first.found) {
        first.errorMessage = "无法从起点到达指定途经站。";
        return first;
    }

    RouteResult second = find_station_path(network, query.viaId, query.endId);
    if (!second.found) {
        second.errorMessage = "无法从指定途经站到达终点。";
        return second;
    }

    // 两段都包含途经站，拼接时跳过第二段的第一个站点。
    first.stationIds.insert(first.stationIds.end(),
                            second.stationIds.begin() + 1,
                            second.stationIds.end());
    first.lineIds.insert(first.lineIds.end(),
                         second.lineIds.begin(), second.lineIds.end());
    update_counts(first);
    return first;
}
