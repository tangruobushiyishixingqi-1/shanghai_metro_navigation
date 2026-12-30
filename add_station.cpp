#include "metro_data.h"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGraphicsLineItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QPoint>
#include <QStringList>
#include <QVariant>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <tuple>
#include <utility>

namespace {

bool reject(std::string& error, const QString& message) {
    error = message.toUtf8().toStdString();
    return false;
}

bool matches(int a, int b, int from, int to) {
    return (a == from && b == to) || (a == to && b == from);
}

bool validate_station_input(const MetroNetwork& network, const MetroViewState& state,
                            const StationInsertRequest& request, std::string& name,
                            std::string& error) {
    name = QString::fromUtf8(request.name.c_str()).trimmed().toUtf8().toStdString();
    if (name.empty()) return reject(error, QStringLiteral("请输入新站名称。"));
    if (network.stationIdByName.count(name) || std::any_of(network.stations.begin(),
        network.stations.end(), [&name](const Station& station) { return station.name == name; })) {
        return reject(error, QStringLiteral("站名已存在，请使用其他名称。"));
    }
    if (request.lineId < 0 || static_cast<std::size_t>(request.lineId) >= network.lines.size()) {
        return reject(error, QStringLiteral("请选择有效线路。"));
    }
    const auto valid = [&network](int id) {
        return id >= 0 && static_cast<std::size_t>(id) < network.stations.size();
    };
    if (!valid(request.fromId) || !valid(request.toId) || request.fromId == request.toId) {
        return reject(error, QStringLiteral("请选择两个不同的有效站点。"));
    }
    const Line& line = network.lines[request.lineId];
    bool adjacent = false;
    for (std::size_t i = 1; i < line.stationIds.size(); ++i) {
        if (matches(line.stationIds[i - 1], line.stationIds[i], request.fromId, request.toId)) {
            adjacent = true;
        }
    }
    if (!adjacent) return reject(error, QStringLiteral("指定的两站在所选线路上不相邻。"));
    if (state.positions.size() != network.stations.size()) {
        return reject(error, QStringLiteral("站点坐标缓存尚未完整加载。"));
    }
    if (!std::isfinite(request.ratio) || request.ratio <= 0 || request.ratio >= 1) {
        return reject(error, QStringLiteral("插入位置必须位于两个站点之间，请避开已有站点。"));
    }
    for (const StationPosition& position : state.positions) {
        if (!std::isfinite(position.x) || !std::isfinite(position.y)) {
            return reject(error, QStringLiteral("站点坐标缓存中存在无效值。"));
        }
    }
    const StationPosition& a = state.positions[request.fromId];
    const StationPosition& b = state.positions[request.toId];
    const double length = std::hypot(b.x - a.x, b.y - a.y);
    if (!std::isfinite(length) || length * std::min(request.ratio, 1 - request.ratio) < 1e-6) {
        return reject(error, QStringLiteral("插入位置过于接近原站点或两站坐标重合。"));
    }
    if (network.stations.size() >= static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return reject(error, QStringLiteral("站点数量超出编号范围。"));
    }
    return true;
}

bool rebuild_adjacency(MetroNetwork& network, std::string& error) {
    network.adj.assign(network.stations.size(), {});
    for (std::size_t i = 0; i < network.stations.size(); ++i) {
        if (network.stations[i].id < 0 || static_cast<std::size_t>(network.stations[i].id) != i) {
            return reject(error, QStringLiteral("站点编号与数组下标不一致。"));
        }
    }
    for (std::size_t i = 0; i < network.lines.size(); ++i) {
        const Line& line = network.lines[i];
        if (line.id < 0 || static_cast<std::size_t>(line.id) != i || line.stationIds.size() < 2) {
            return reject(error, QStringLiteral("线路数据无效，无法重建网络。"));
        }
        for (int id : line.stationIds) {
            if (id < 0 || static_cast<std::size_t>(id) >= network.stations.size()) {
                return reject(error, QStringLiteral("线路引用了无效站点。"));
            }
        }
        std::set<std::pair<int, int>> added;
        for (std::size_t j = 1; j < line.stationIds.size(); ++j) {
            const int a = line.stationIds[j - 1], b = line.stationIds[j];
            if (a == b) return reject(error, QStringLiteral("线路中存在连续重复站点。"));
            if (added.emplace(std::min(a, b), std::max(a, b)).second) {
                network.adj[a].push_back(Edge{b, line.id});
                network.adj[b].push_back(Edge{a, line.id});
            }
        }
    }
    return true;
}

struct Hit {
    StationInsertRequest request;
    double distance;
};

// 容差在屏幕坐标中计算，缩放地图不会改变8像素的点击范围。
std::vector<Hit> find_segments_at(const QGraphicsView& view, const QPoint& point) {
    std::vector<Hit> hits;
    if (!view.scene()) return hits;
    const QRectF region = view.mapToScene(QRect(point - QPoint(8, 8), QSize(17, 17))).boundingRect();
    std::set<std::tuple<int, int, int>> seen;
    for (QGraphicsItem* item : view.scene()->items(region, Qt::IntersectsItemBoundingRect)) {
        if (!item->isVisible() || item->data(0).toString() != "segment") continue;
        QGraphicsLineItem* segment = qgraphicsitem_cast<QGraphicsLineItem*>(item);
        if (!segment) continue;
        const QPointF a = view.viewportTransform().map(segment->mapToScene(segment->line().p1()));
        const QPointF b = view.viewportTransform().map(segment->mapToScene(segment->line().p2()));
        const QPointF delta = b - a;
        const double lengthSquared = QPointF::dotProduct(delta, delta);
        if (lengthSquared < 1e-12) continue;
        const double ratio = qBound(0.0, QPointF::dotProduct(QPointF(point) - a, delta) / lengthSquared, 1.0);
        const QPointF difference = QPointF(point) - (a + delta * ratio);
        const double distance = std::hypot(difference.x(), difference.y());
        if (distance > 8) continue;
        // 图元的2、3、4号数据分别为起点、终点、线路编号。
        StationInsertRequest request;
        request.fromId = item->data(2).toInt();
        request.toId = item->data(3).toInt();
        request.lineId = item->data(4).toInt();
        request.ratio = item->data(5).isValid() && item->data(6).isValid()
            ? item->data(5).toDouble() + (item->data(6).toDouble() - item->data(5).toDouble()) * ratio
            : ratio;
        if (seen.emplace(request.fromId, request.toId, request.lineId).second) {
            hits.push_back(Hit{request, distance});
        } else {
            // 同一站间区间可能含多个折段，保留距鼠标最近的那一段。
            for (Hit& hit : hits) {
                if (hit.request.lineId == request.lineId && hit.request.fromId == request.fromId &&
                    hit.request.toId == request.toId && distance < hit.distance) hit = Hit{request, distance};
            }
        }
    }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        if (a.distance != b.distance) return a.distance < b.distance;
        return std::tie(a.request.lineId, a.request.fromId, a.request.toId) <
               std::tie(b.request.lineId, b.request.fromId, b.request.toId);
    });
    return hits;
}

void handle_map_context_menu(QGraphicsView& view, const MetroNetwork& network,
                             const StationInsertHandler& onInsert, const QPoint& point,
                             const std::function<void()>& onAddLine) {
    if (view.property("lineDrawingActive").toBool()) return;
    QMenu menu(view.viewport());
    menu.setObjectName("stationContextMenu");
    QAction* action = menu.addAction(QStringLiteral("新增自定义站点"));
    action->setObjectName("addCustomStationAction");
    QAction* addLine = menu.addAction(QStringLiteral("新增自定义线路"));
    addLine->setObjectName("addCustomLineAction");
    addLine->setEnabled(static_cast<bool>(onAddLine));
    QAction* selectedAction = menu.exec(view.viewport()->mapToGlobal(point));
    if (selectedAction == addLine) { if (onAddLine) onAddLine(); return; }
    if (selectedAction != action) return;
    const std::vector<Hit> hits = find_segments_at(view, point);
    if (hits.empty()) {
        QMessageBox::information(&view, QStringLiteral("新增自定义站点"),
            QStringLiteral("未识别到站间线段，请在两个站点之间的线路上右键。"));
        return;
    }
    std::size_t selected = 0;
    if (hits.size() > 1) {
        QStringList choices;
        for (const Hit& hit : hits) {
            const StationInsertRequest& r = hit.request;
            choices.push_back(QStringLiteral("%1：%2 — %3")
                .arg(QString::fromUtf8(network.lines[r.lineId].name.c_str()))
                .arg(QString::fromUtf8(network.stations[r.fromId].name.c_str()))
                .arg(QString::fromUtf8(network.stations[r.toId].name.c_str())));
        }
        bool accepted = false;
        const QString choice = QInputDialog::getItem(&view, QStringLiteral("选择插入位置"),
            QStringLiteral("当前位置靠近多条线段，请选择线路和区间："), choices, 0, false, &accepted);
        if (!accepted) return;
        selected = static_cast<std::size_t>(choices.indexOf(choice));
        if (selected >= hits.size()) return;
    }
    const StationInsertRequest& preset = hits[selected].request;
    if (preset.ratio <= 0 || preset.ratio >= 1) {
        QMessageBox::information(&view, QStringLiteral("新增自定义站点"),
            QStringLiteral("请在两个站点之间右键，避开已有站点；必要时先放大地图。"));
        return;
    }
    show_add_station_dialog(network, &view, onInsert, preset);
}

}  // namespace

bool insert_station(MetroNetwork& network, MetroViewState& viewState,
                     const StationInsertRequest& request, std::string& error) {
    std::string name;
    if (!validate_station_input(network, viewState, request, name, error)) return false;
    MetroNetwork updated = network;
    MetroViewState updatedView = viewState;
    const int id = static_cast<int>(updated.stations.size());
    updated.stations.push_back(Station{id, name});
    updated.stationIdByName[name] = id;
    const StationPosition a = viewState.positions[request.fromId], b = viewState.positions[request.toId];
    StationPosition position;
    position.x = a.x + (b.x - a.x) * request.ratio;
    position.y = a.y + (b.y - a.y) * request.ratio;
    const std::vector<int> old = updated.lines[request.lineId].stationIds;
    // 自定义线路按沿折线的距离插站，保留原有折点。
    for (LineGeometry& geometry : updatedView.lineGeometries) {
        if (geometry.lineId != request.lineId) continue;
        if (geometry.stationOffsets.size() != old.size())
            return reject(error, QStringLiteral("自定义线路的几何数据不完整。"));
        std::vector<double> offsets;
        for (std::size_t i = 0; i < old.size(); ++i) {
            offsets.push_back(geometry.stationOffsets[i]);
            if (i + 1 < old.size() && matches(old[i], old[i + 1], request.fromId, request.toId)) {
                const double ratio = old[i] == request.fromId ? request.ratio : 1 - request.ratio;
                const double at = geometry.stationOffsets[i] +
                    (geometry.stationOffsets[i + 1] - geometry.stationOffsets[i]) * ratio;
                if (!polyline_position(geometry.points, at, position))
                    return reject(error, QStringLiteral("无法计算折线上的插入位置。"));
                offsets.push_back(at);
            }
        }
        geometry.stationOffsets = std::move(offsets);
    }
    updatedView.positions.push_back(position);
    std::vector<int> sequence;
    for (std::size_t i = 0; i < old.size(); ++i) {
        sequence.push_back(old[i]);
        // 分支遍历中同一连接可能多次出现，两个方向均要插入。
        if (i + 1 < old.size() && matches(old[i], old[i + 1], request.fromId, request.toId)) sequence.push_back(id);
    }
    updated.lines[request.lineId].stationIds = std::move(sequence);
    if (!rebuild_adjacency(updated, error)) return false;
    updatedView.stations.clear();
    updatedView.segments.clear();
    network = std::move(updated);
    viewState = std::move(updatedView);
    error.clear();
    return true;
}

void show_add_station_dialog(const MetroNetwork& network, QWidget* parent,
                             const StationInsertHandler& onInsert,
                             const StationInsertRequest& preset) {
    QDialog dialog(parent);
    dialog.setObjectName("addStationDialog");
    dialog.setWindowTitle(QStringLiteral("新增自定义站点"));
    dialog.setMinimumWidth(420);
    QVBoxLayout* layout = new QVBoxLayout(&dialog);
    QFormLayout* form = new QFormLayout;
    QLineEdit* name = new QLineEdit(&dialog);
    name->setObjectName("newStationName");
    name->setPlaceholderText(QStringLiteral("请输入不重复的新站名称"));
    QComboBox* line = new QComboBox(&dialog);
    line->setObjectName("newStationLine");
    QComboBox* interval = new QComboBox(&dialog);
    interval->setObjectName("newStationInterval");
    for (const Line& value : network.lines) line->addItem(QString::fromUtf8(value.name.c_str()), value.id);
    const auto populate = [&network, line, interval]() {
        interval->clear();
        const int lineId = line->currentData().toInt();
        if (line->currentIndex() < 0 || lineId < 0 || static_cast<std::size_t>(lineId) >= network.lines.size()) return;
        std::set<std::pair<int, int>> seen;
        const auto& ids = network.lines[lineId].stationIds;
        for (std::size_t i = 1; i < ids.size(); ++i) {
            const int a = ids[i - 1], b = ids[i];
            if (!seen.emplace(std::min(a, b), std::max(a, b)).second) continue;
            interval->addItem(QString::fromUtf8(network.stations[a].name.c_str()) + " — " +
                QString::fromUtf8(network.stations[b].name.c_str()), QPoint(a, b));
        }
    };
    QObject::connect(line, static_cast<void(QComboBox::*)(int)>(&QComboBox::currentIndexChanged),
                     &dialog, [populate](int) { populate(); });
    populate();
    if (preset.lineId >= 0) {
        line->setCurrentIndex(line->findData(preset.lineId));
        for (int i = 0; i < interval->count(); ++i) {
            const QPoint pair = interval->itemData(i).toPoint();
            if (matches(pair.x(), pair.y(), preset.fromId, preset.toId)) {
                interval->setCurrentIndex(i);
                break;
            }
        }
    }
    form->addRow(QStringLiteral("新站名称"), name);
    form->addRow(QStringLiteral("所属线路"), line);
    form->addRow(QStringLiteral("插入位置"), interval);
    layout->addLayout(form);
    QLabel* hint = new QLabel(&dialog);
    hint->setObjectName("newStationHint");
    hint->setWordWrap(true);
    const auto updateHint = [hint, line, interval]() {
        hint->setText(QStringLiteral("将在 %1 的 %2 之间新增站点。\n仅本次运行有效，不写入原始 JSON。")
            .arg(line->currentText()).arg(interval->currentText()));
    };
    QObject::connect(interval, static_cast<void(QComboBox::*)(int)>(&QComboBox::currentIndexChanged),
                     &dialog, [updateHint](int) { updateHint(); });
    updateHint();
    layout->addWidget(hint);
    QLabel* errorLabel = new QLabel(&dialog);
    errorLabel->setObjectName("newStationError");
    errorLabel->setWordWrap(true);
    errorLabel->setStyleSheet("color:#b42318;");
    errorLabel->hide();
    layout->addWidget(errorLabel);
    QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("确定添加"));
    buttons->button(QDialogButtonBox::Ok)->setObjectName("confirmAddStationButton");
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&]() {
        StationInsertRequest request;
        request.name = name->text().toUtf8().toStdString();
        request.lineId = line->currentIndex() < 0 ? -1 : line->currentData().toInt();
        const QPoint pair = interval->currentData().toPoint();
        request.fromId = interval->currentIndex() < 0 ? -1 : pair.x();
        request.toId = interval->currentIndex() < 0 ? -1 : pair.y();
        if (request.lineId == preset.lineId && matches(pair.x(), pair.y(), preset.fromId, preset.toId)) {
            request.ratio = pair.x() == preset.fromId ? preset.ratio : 1 - preset.ratio;
        }
        std::string error;
        if (!onInsert || !onInsert(request, error)) {
            errorLabel->setText(error.empty() ? QStringLiteral("新增站点尚未接入。") : QString::fromUtf8(error.c_str()));
            errorLabel->show();
            dialog.adjustSize();
            return;
        }
        dialog.accept();
    });
    name->setFocus();
    dialog.exec();
}

void install_station_context_menu(QGraphicsView& view, const MetroNetwork& network,
                                   const StationInsertHandler& onInsert,
                                   const std::function<void()>& onAddLine) {
    // QGraphicsView 会转发视口的右键事件；信号位置仍以视口为坐标原点。
    view.setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(&view, &QWidget::customContextMenuRequested, &view,
        [&view, &network, onInsert, onAddLine](const QPoint& point) {
            handle_map_context_menu(view, network, onInsert, point, onAddLine);
        });
}
