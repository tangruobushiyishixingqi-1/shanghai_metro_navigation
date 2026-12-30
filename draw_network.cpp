#include "metro_data.h"

#include <QBrush>
#include <QColor>
#include <QFile>
#include <QFont>
#include <QGraphicsEllipseItem>
#include <QGraphicsLineItem>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLineF>
#include <QPen>
#include <QPointF>
#include <QStringList>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace {

// 线段统一使用较小站号、较大站号、线路编号作为标识。
using SegmentKey = std::tuple<int, int, int>;
enum ItemRole { KindRole = 0, StationRole, FromRole, ToRole, LineRole };

bool fail(std::string& error, const QString& message) {
    error = message.toUtf8().toStdString();
    return false;
}

bool load_positions(const MetroNetwork& network, const std::string& filePath,
                    std::vector<QPointF>& positions, std::string& error) {
    QFile file(QString::fromUtf8(filePath.c_str()));
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(error, QStringLiteral("无法读取绘图坐标文件：%1；%2")
                    .arg(file.fileName()).arg(file.errorString()));
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        return fail(error, QStringLiteral("读取绘图坐标失败：%1").arg(file.errorString()));
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return fail(error, QStringLiteral("坐标文件必须是有效的 JSON 对象：%1")
                    .arg(parseError.errorString()));
    }
    const QJsonValue stationsValue = document.object().value("stations");
    if (!stationsValue.isArray()) {
        return fail(error, QStringLiteral("坐标文件缺少 stations 数组。"));
    }
    const QJsonArray stations = stationsValue.toArray();
    if (static_cast<std::size_t>(stations.size()) != network.stations.size()) {
        return fail(error, QStringLiteral("坐标文件与当前网络的站点数量不一致。"));
    }
    positions.resize(network.stations.size());
    std::vector<bool> seen(network.stations.size(), false);
    for (const QJsonValue& value : stations) {
        if (!value.isObject()) {
            return fail(error, QStringLiteral("坐标文件中的站点必须是对象。"));
        }
        const QJsonObject station = value.toObject();
        const QJsonValue idValue = station.value("id");
        const double number = idValue.toDouble(-1);
        if (!idValue.isDouble() || !std::isfinite(number) || number < 0 ||
            number > std::numeric_limits<int>::max() || std::floor(number) != number ||
            number >= static_cast<double>(network.stations.size())) {
            return fail(error, QStringLiteral("坐标文件存在无效站点编号。"));
        }
        const int id = static_cast<int>(number);
        if (seen[id] || !station.value("name").isString() ||
            station.value("name").toString().toUtf8().toStdString() != network.stations[id].name) {
            return fail(error, QStringLiteral("站点 %1 重复，或坐标文件中的站名与网络不一致。")
                        .arg(id));
        }
        const QJsonValue x = station.value("x"), y = station.value("y");
        if (!x.isDouble() || !y.isDouble() ||
            !std::isfinite(x.toDouble()) || !std::isfinite(y.toDouble())) {
            return fail(error, QStringLiteral("站点 %1 缺少有效的 x、y 坐标。").arg(id));
        }
        positions[id] = QPointF(x.toDouble(), y.toDouble());
        seen[id] = true;
    }
    return true;
}

QColor line_color(const Line& line) {
    static const std::map<std::string, QColor> colors = {
        {"1号线", QColor("#e3002b")}, {"2号线", QColor("#8cc220")},
        {"3号线", QColor("#f2c900")}, {"4号线", QColor("#461d84")},
        {"5号线", QColor("#944d9a")}, {"6号线", QColor("#d40068")},
        {"7号线", QColor("#ed6f00")}, {"8号线", QColor("#0094d8")},
        {"9号线", QColor("#62b8dc")}, {"10号线", QColor("#b59bc8")},
        {"11号线", QColor("#871c2b")}, {"12号线", QColor("#007a60")},
        {"13号线", QColor("#df86b0")}, {"14号线", QColor("#616020")},
        {"15号线", QColor("#aa956d")}, {"16号线", QColor("#64ac98")},
        {"17号线", QColor("#bb796f")}, {"18号线", QColor("#a77e3e")},
        {"磁浮线", QColor("#008187")}, {"浦江线", QColor("#8b8c8d")},
        {"市域机场线", QColor("#0068a6")}
    };
    const auto found = colors.find(line.name);
    if (found != colors.end()) {
        return found->second;
    }
    return QColor::fromHsv(static_cast<int>((static_cast<long long>(line.id) * 137) % 360),
                          180, 190);
}

bool line_crosses_label(const QLineF& line, const QRectF& rectangle) {
    const QRectF bounds = QRectF(line.p1(), line.p2()).normalized().adjusted(-3, -3, 3, 3);
    if (!rectangle.intersects(bounds)) {
        return false;
    }
    if (rectangle.contains(line.p1()) || rectangle.contains(line.p2())) {
        return true;
    }
    const QLineF sides[] = {
        QLineF(rectangle.topLeft(), rectangle.topRight()),
        QLineF(rectangle.topRight(), rectangle.bottomRight()),
        QLineF(rectangle.bottomRight(), rectangle.bottomLeft()),
        QLineF(rectangle.bottomLeft(), rectangle.topLeft())
    };
    for (const QLineF& side : sides) {
        if (line.intersects(side, nullptr) == QLineF::BoundedIntersection) {
            return true;
        }
    }
    return false;
}

bool overlapping_tracks(const QLineF& a, const QLineF& b) {
    const QPointF delta = a.p2() - a.p1();
    const double squared = QPointF::dotProduct(delta, delta);
    if (squared < 1e-12) return false;
    const auto cross = [&delta](const QPointF& v) { return delta.x() * v.y() - delta.y() * v.x(); };
    const double tolerance = std::sqrt(squared) * 1e-6;
    if (std::abs(cross(b.p1() - a.p1())) > tolerance ||
        std::abs(cross(b.p2() - a.p1())) > tolerance) return false;
    const double t1 = QPointF::dotProduct(b.p1() - a.p1(), delta) / squared;
    const double t2 = QPointF::dotProduct(b.p2() - a.p1(), delta) / squared;
    return std::min(1.0, std::max(t1, t2)) - std::max(0.0, std::min(t1, t2)) > 1e-6;
}

// 尝试站点周围的八个方向，避让站点、已有站名和轨道线段。
QPointF label_position(const QPointF& point, const QRectF& label,
                       const std::vector<QPointF>& positions,
                       const std::vector<QRectF>& placedLabels,
                       const std::vector<QLineF>& drawnLines) {
    const qreal w = label.width(), h = label.height(), gap = 10;
    const std::vector<QPointF> offsets = {
        QPointF(gap, -h / 2), QPointF(-w - gap, -h / 2),
        QPointF(-w / 2, -h - gap), QPointF(-w / 2, gap),
        QPointF(gap, -h - gap), QPointF(-w - gap, -h - gap),
        QPointF(gap, gap), QPointF(-w - gap, gap)
    };
    qreal bestScore = std::numeric_limits<qreal>::max();
    QPointF best = offsets.front();
    for (std::size_t i = 0; i < offsets.size(); ++i) {
        const QRectF rectangle(point + offsets[i], label.size());
        qreal score = static_cast<qreal>(i) * 0.01;
        for (const QRectF& existing : placedLabels) {
            const QRectF overlap = rectangle.intersected(existing);
            score += overlap.width() * overlap.height() * 10;
        }
        for (const QPointF& station : positions) {
            const QRectF overlap = rectangle.intersected(
                QRectF(station.x() - 8, station.y() - 8, 16, 16));
            score += overlap.width() * overlap.height() * 30;
        }
        for (const QLineF& line : drawnLines) {
            if (line_crosses_label(line, rectangle.adjusted(-2, -2, 2, 2))) {
                score += 5000;
            }
        }
        if (score < bestScore) {
            bestScore = score;
            best = offsets[i];
        }
    }
    return best;
}

}  // namespace

bool draw_network(const MetroNetwork& network, const std::string& dataFilePath,
                   MetroViewState& viewState, QGraphicsScene& scene,
                   std::string& error) {
    // 先校验数据；失败时保留调用者已有的场景和显示状态。
    std::set<SegmentKey> segments;
    std::vector<std::set<int>> stationLines(network.stations.size());
    for (std::size_t i = 0; i < network.stations.size(); ++i) {
        if (network.stations[i].id < 0 ||
            static_cast<std::size_t>(network.stations[i].id) != i) {
            return fail(error, QStringLiteral("网络站点编号必须对应数组下标。"));
        }
    }
    for (std::size_t i = 0; i < network.lines.size(); ++i) {
        const Line& line = network.lines[i];
        if (line.id < 0 || static_cast<std::size_t>(line.id) != i ||
            line.stationIds.size() < 2) {
            return fail(error, QStringLiteral("网络线路编号或站点序列无效。"));
        }
        for (int id : line.stationIds) {
            if (id < 0 || static_cast<std::size_t>(id) >= network.stations.size()) {
                return fail(error, QStringLiteral("线路引用了无效站点。"));
            }
            stationLines[id].insert(line.id);
        }
        for (std::size_t j = 1; j < line.stationIds.size(); ++j) {
            const int a = line.stationIds[j - 1], b = line.stationIds[j];
            if (a == b) {
                return fail(error, QStringLiteral("线路包含连续重复站点。"));
            }
            segments.emplace(std::min(a, b), std::max(a, b), line.id);
        }
    }
    std::vector<QPointF> positions;
    if (viewState.positions.empty()) {
        if (!load_positions(network, dataFilePath, positions, error)) return false;
    } else {
        if (viewState.positions.size() != network.stations.size()) {
            return fail(error, QStringLiteral("内存坐标数量与站点数量不一致。"));
        }
        for (const StationPosition& point : viewState.positions) {
            if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
                return fail(error, QStringLiteral("内存中存在无效站点坐标。"));
            }
            positions.push_back(QPointF(point.x, point.y));
        }
    }

    MetroViewState preparedState = viewState;
    if (preparedState.positions.empty()) {
        for (const QPointF& point : positions) {
            StationPosition cached;
            cached.x = point.x();
            cached.y = point.y();
            preparedState.positions.push_back(cached);
        }
    }
    if (preparedState.stations.empty() && preparedState.segments.empty()) {
        for (const Station& station : network.stations) {
            StationViewState state;
            state.stationId = station.id;
            preparedState.stations.push_back(state);
        }
        for (const SegmentKey& key : segments) {
            SegmentViewState state;
            state.fromId = std::get<0>(key);
            state.toId = std::get<1>(key);
            state.lineId = std::get<2>(key);
            preparedState.segments.push_back(state);
        }
    }
    std::set<int> stateStations;
    std::set<SegmentKey> stateSegments;
    for (const StationViewState& state : preparedState.stations) {
        if (state.stationId < 0 ||
            static_cast<std::size_t>(state.stationId) >= network.stations.size() ||
            !stateStations.insert(state.stationId).second) {
            return fail(error, QStringLiteral("站点显示状态包含重复或无效编号。"));
        }
    }
    for (const SegmentViewState& state : preparedState.segments) {
        const SegmentKey key(state.fromId, state.toId, state.lineId);
        if (segments.count(key) == 0 || !stateSegments.insert(key).second) {
            return fail(error, QStringLiteral("线段显示状态包含重复或无效连接。"));
        }
    }
    if (stateStations.size() != network.stations.size() || stateSegments != segments) {
        return fail(error, QStringLiteral("显示状态未覆盖当前网络的全部站点和线段。"));
    }

    // 每个逻辑站间区间可以对应多段折线；图元仍携带相同的站对和线路编号。
    struct TrackPiece { SegmentKey key; QLineF line; double fromRatio; double toRatio; };
    std::vector<TrackPiece> tracks;
    std::map<int, const LineGeometry*> geometries;
    for (const LineGeometry& geometry : preparedState.lineGeometries) {
        if (geometry.lineId < 0 || static_cast<std::size_t>(geometry.lineId) >= network.lines.size() ||
            !geometries.emplace(geometry.lineId, &geometry).second) {
            return fail(error, QStringLiteral("自定义线路几何编号无效或重复。"));
        }
        const auto& ids = network.lines[geometry.lineId].stationIds;
        std::vector<double> lengths;
        if (!polyline_lengths(geometry.points, lengths) || geometry.stationOffsets.size() != ids.size())
            return fail(error, QStringLiteral("自定义线路折线或站点距离数据无效。"));
        if (std::abs(geometry.stationOffsets.front()) > 1e-6 ||
            std::abs(geometry.stationOffsets.back() - lengths.back()) > 1e-6)
            return fail(error, QStringLiteral("自定义线路端点缺少站点。"));
        for (std::size_t i = 0; i < ids.size(); ++i) {
            StationPosition at;
            const double offset = geometry.stationOffsets[i];
            if (!polyline_position(geometry.points, offset, at) ||
                QLineF(QPointF(at.x, at.y), positions[ids[i]]).length() > 1e-6 ||
                (i > 0 && offset - geometry.stationOffsets[i - 1] < 1e-6))
                return fail(error, QStringLiteral("自定义线路站点位置与折线不一致。"));
        }
        for (std::size_t i = 1; i < ids.size(); ++i) {
            const int from = ids[i - 1], to = ids[i];
            const SegmentKey key(std::min(from, to), std::max(from, to), geometry.lineId);
            const double start = geometry.stationOffsets[i - 1], end = geometry.stationOffsets[i];
            std::vector<double> cuts{start};
            for (double offset : lengths) if (offset > start && offset < end) cuts.push_back(offset);
            cuts.push_back(end);
            for (std::size_t j = 1; j < cuts.size(); ++j) {
                StationPosition a, b;
                if (!polyline_position(geometry.points, cuts[j - 1], a) ||
                    !polyline_position(geometry.points, cuts[j], b))
                    return fail(error, QStringLiteral("无法读取自定义线路折点。"));
                double r0 = (cuts[j - 1] - start) / (end - start), r1 = (cuts[j] - start) / (end - start);
                if (from > to) { r0 = 1 - r0; r1 = 1 - r1; }
                tracks.push_back(TrackPiece{key, QLineF(QPointF(a.x, a.y), QPointF(b.x, b.y)), r0, r1});
            }
        }
    }
    for (const SegmentKey& key : segments) {
        if (geometries.count(std::get<2>(key))) continue;
        const QLineF line(positions[std::get<0>(key)], positions[std::get<1>(key)]);
        if (!std::isfinite(line.length())) return fail(error, QStringLiteral("站点坐标范围过大。"));
        tracks.push_back(TrackPiece{key, line, 0, 1});
    }
    QGraphicsScene prepared;
    std::vector<QGraphicsItem*> rootItems;
    std::vector<QLineF> drawnLines;
    std::vector<std::set<int>> sharedLines(tracks.size());
    for (std::size_t i = 0; i < tracks.size(); ++i) sharedLines[i].insert(std::get<2>(tracks[i].key));
    // 按每一段实际几何识别共线，兼容在共享区间中插站及自定义折线。
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        for (std::size_t j = i + 1; j < tracks.size(); ++j) {
            const int a = std::get<2>(tracks[i].key), b = std::get<2>(tracks[j].key);
            if (a != b && overlapping_tracks(tracks[i].line, tracks[j].line)) {
                sharedLines[i].insert(b);
                sharedLines[j].insert(a);
            }
        }
    }
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        const TrackPiece& track = tracks[i];
        const int a = std::get<0>(track.key), b = std::get<1>(track.key), lineId = std::get<2>(track.key);
        const std::set<int>& siblings = sharedLines[i];
        const qreal slot = std::distance(siblings.begin(), siblings.find(lineId));
        const qreal offset = (slot - (static_cast<qreal>(siblings.size()) - 1) / 2) * 5.5;
        const QPointF delta = track.line.p2() - track.line.p1();
        const qreal length = track.line.length();
        QPointF direction = length > 0 ? delta / length : QPointF();
        if (direction.x() < -1e-9 || (std::abs(direction.x()) <= 1e-9 && direction.y() < 0)) direction = -direction;
        const QPointF shift(-direction.y() * offset, direction.x() * offset);
        QPen pen(line_color(network.lines[lineId]), 4.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        QGraphicsLineItem* item = prepared.addLine(
            QLineF(track.line.p1() + shift, track.line.p2() + shift), pen);
        drawnLines.push_back(item->line());
        item->setZValue(0);
        item->setData(KindRole, "segment");
        item->setData(FromRole, a);
        item->setData(ToRole, b);
        item->setData(LineRole, lineId);
        // 沿实际折线的区间比例，供右键插站使用（不再按端点直线插值）。
        item->setData(5, track.fromRatio);
        item->setData(6, track.toRatio);
        item->setToolTip(QString::fromUtf8(network.lines[lineId].name.c_str()) + "\n" +
                         QString::fromUtf8(network.stations[a].name.c_str()) + " — " +
                         QString::fromUtf8(network.stations[b].name.c_str()));
        rootItems.push_back(item);
    }

    // 站点只画一次；先为换乘站安排站名位置，文字随父站点一起隐藏。
    std::vector<int> order;
    for (const Station& station : network.stations) {
        order.push_back(station.id);
    }
    std::stable_sort(order.begin(), order.end(), [&stationLines](int a, int b) {
        return stationLines[a].size() > stationLines[b].size();
    });
    QFont font;
    font.setPixelSize(12);
    std::vector<QRectF> placedLabels;
    for (int id : order) {
        const bool interchange = stationLines[id].size() > 1;
        const qreal radius = interchange ? 7 : 4.5;
        const QColor color = interchange || stationLines[id].empty()
            ? QColor("#343b43") : line_color(network.lines[*stationLines[id].begin()]);
        QGraphicsEllipseItem* node = prepared.addEllipse(
            -radius, -radius, radius * 2, radius * 2, QPen(color, interchange ? 2 : 1.5),
            QBrush(Qt::white));
        node->setPos(positions[id]);
        node->setZValue(1);
        node->setData(KindRole, "station");
        node->setData(StationRole, id);
        const QString name = QString::fromUtf8(network.stations[id].name.c_str());
        QStringList names;
        for (int lineId : stationLines[id]) {
            names.push_back(QString::fromUtf8(network.lines[lineId].name.c_str()));
        }
        node->setToolTip(name + "\n" + names.join(" / "));
        QGraphicsSimpleTextItem* label = new QGraphicsSimpleTextItem(name, node);
        label->setFont(font);
        label->setBrush(QColor("#222b33"));
        label->setPos(label_position(positions[id], label->boundingRect(), positions,
                                     placedLabels, drawnLines));
        label->setZValue(1);
        label->setToolTip(node->toolTip());
        placedLabels.push_back(label->boundingRect().translated(positions[id] + label->pos())
                               .adjusted(-2, -1, 2, 1));
        rootItems.push_back(node);
    }

    const QRectF bounds = rootItems.empty() ? QRectF(0, 0, 1, 1)
        : prepared.itemsBoundingRect().adjusted(-40, -40, 40, 40);
    scene.clear();
    for (QGraphicsItem* item : rootItems) {
        scene.addItem(item);  // Qt 同时将图元从 prepared 场景移除。
    }
    scene.setBackgroundBrush(Qt::white);
    scene.setSceneRect(bounds);
    viewState = std::move(preparedState);
    update_network_visibility(viewState, scene);
    error.clear();
    return true;
}

void update_network_visibility(const MetroViewState& viewState, QGraphicsScene& scene) {
    std::map<int, bool> stations;
    std::map<SegmentKey, bool> segments;
    for (const StationViewState& state : viewState.stations) {
        stations[state.stationId] = state.visible;
    }
    for (const SegmentViewState& state : viewState.segments) {
        segments[SegmentKey(state.fromId, state.toId, state.lineId)] = state.visible;
    }
    for (QGraphicsItem* item : scene.items()) {
        const QString kind = item->data(KindRole).toString();
        if (kind == "station") {
            const auto found = stations.find(item->data(StationRole).toInt());
            item->setVisible(found != stations.end() && found->second);
        } else if (kind == "segment") {
            const SegmentKey key(item->data(FromRole).toInt(), item->data(ToRole).toInt(),
                                 item->data(LineRole).toInt());
            const auto found = segments.find(key);
            item->setVisible(found != segments.end() && found->second);
        }
    }
}
