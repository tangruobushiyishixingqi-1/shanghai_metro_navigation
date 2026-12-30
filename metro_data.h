#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <functional>

// 站点：同一个换乘站只保存一份
struct Station {
    int id;
    std::string name;
};

// 线路：按顺序保存经过的站点编号
struct Line {
    int id;
    std::string name;
    std::vector<int> stationIds;
};

// 边：记录相邻站点及连接它们的线路
struct Edge {
    int to;
    int lineId;
};

// 地铁网络数据
struct MetroNetwork {
    // 站点编号、线路编号分别对应各自数组的下标
    std::vector<Station> stations;
    std::vector<Line> lines;

    // 根据站名查询站点编号
    std::unordered_map<std::string, int> stationIdByName;

    // adj[u] 保存从站点 u 出发的连接
    // 根据线路表生成，双向连接分别存储
    std::vector<std::vector<Edge>> adj;
};

// 一次路线查询的条件
struct RouteQuery {
    int startId;
    int endId;
    int viaId = -1;  // -1 表示未指定途经站
};

// 路径计算结果
struct RouteResult {
    bool found = false;
    std::string errorMessage;

    // 按乘车顺序排列的站点
    std::vector<int> stationIds;

    // lineIds[i] 对应 stationIds[i] 到 stationIds[i + 1]
    std::vector<int> lineIds;

    int stopCount = 0;      // 乘坐的站间区间数
    int transferCount = 0;  // 换乘次数，首次上车不计入
};

RouteResult count_shortest_stations(
    const MetroNetwork& network,
    const RouteQuery& query
);

RouteResult count_shortest_transfer(
    const MetroNetwork& network,
    const RouteQuery& query
);


// 单个站点的显示状态
struct StationViewState {
    int stationId = -1;
    bool visible = true;
};

// 单个站间线段的显示状态
struct SegmentViewState {
    int fromId = -1;
    int toId = -1;
    int lineId = -1;
    bool visible = true;
};

// 画布坐标仅保存在当前运行的前端缓存中。
struct StationPosition {
    double x = 0;
    double y = 0;
};

// 自定义线路的折线；stationOffsets 与线路站点顺序对应，单位为沿折线的距离。
struct LineGeometry {
    int lineId = -1;
    std::vector<StationPosition> points;
    std::vector<double> stationOffsets;
};

// 整张地铁图的显示状态
struct MetroViewState {
    std::vector<StationViewState> stations;
    std::vector<SegmentViewState> segments;
    std::vector<StationPosition> positions;
    std::vector<LineGeometry> lineGeometries;
};


class QGraphicsScene;

bool draw_network(
    const MetroNetwork& network,
    const std::string& dataFilePath,
    MetroViewState& viewState,
    QGraphicsScene& scene,
    std::string& error
);

void update_network_visibility(
    const MetroViewState& viewState,
    QGraphicsScene& scene
);


// 路线查询方式
enum class RouteSortMethod {
    FewestStations,
    FewestTransfers
};

// 最多返回5个不同站点路径；同一路径选择换乘更少的线路组合。
std::vector<RouteResult> find_route_options(
    const MetroNetwork& network,
    const RouteQuery& query,
    RouteSortMethod method,
    std::string& error,
    int maxRoutes = 5
);

using RouteQueryHandler = std::function<bool(
    const RouteQuery&, RouteSortMethod, std::vector<RouteResult>&, std::string&
)>;

using RouteSelectionHandler = std::function<void(
    const RouteQuery&, RouteSortMethod, const RouteResult&
)>;

class QWidget;

QWidget* create_station_panel(
    const MetroNetwork& network,
    QWidget* parent,
    const RouteQueryHandler& onConfirm,
    const RouteSelectionHandler& onSelect,
    const std::function<void()>& onAddStation = std::function<void()>(),
    const std::function<void()>& onAddLine = std::function<void()>()
);


// 插入位置：在指定线路的两个相邻站点之间，ratio 为距 fromId 的比例。
struct StationInsertRequest {
    std::string name;
    int lineId = -1;
    int fromId = -1;
    int toId = -1;
    double ratio = 0.5;
};

using StationInsertHandler = std::function<bool(
    const StationInsertRequest&, std::string&
)>;

bool insert_station(
    MetroNetwork& network,
    MetroViewState& viewState,
    const StationInsertRequest& request,
    std::string& error
);

void show_add_station_dialog(
    const MetroNetwork& network,
    QWidget* parent,
    const StationInsertHandler& onInsert,
    const StationInsertRequest& preset = StationInsertRequest()
);

class QGraphicsView;
void install_station_context_menu(
    QGraphicsView& view,
    const MetroNetwork& network,
    const StationInsertHandler& onInsert,
    const std::function<void()>& onAddLine = std::function<void()>()
);

void refresh_station_panel(QWidget* panel);

// 草稿站点：已有站点使用 existingStationId，新站使用 name。
struct LineDraftStation {
    int existingStationId = -1;
    std::string name;
    double offset = 0;
};

struct LineDraftRequest {
    std::string name;
    std::vector<StationPosition> points;
    std::vector<LineDraftStation> stations;
};

using LineInsertHandler = std::function<bool(const LineDraftRequest&, std::string&)>;

// 折线几何工具；非法输入返回 false，不改写输出。
bool polyline_lengths(const std::vector<StationPosition>& points,
                      std::vector<double>& lengths);
bool polyline_position(const std::vector<StationPosition>& points,
                       double offset, StationPosition& result);
bool insert_custom_line(MetroNetwork& network, MetroViewState& viewState,
                        const LineDraftRequest& request, std::string& error);

class QMainWindow;
// 返回进入绘制模式的回调；控制器和工具栏由窗口负责销毁。
std::function<void()> install_line_drawing(
    QMainWindow& window, QGraphicsView& view, const MetroNetwork& network,
    const MetroViewState& viewState, QWidget* stationPanel,
    const std::function<void()>& showFullNetwork, const LineInsertHandler& onInsert
);
