#include "metro_data.h"

#include <QAction>
#include <QApplication>
#include <QCompleter>
#include <QEvent>
#include <QGraphicsItemGroup>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPushButton>
#include <QSizePolicy>
#include <QStatusBar>
#include <QToolBar>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace {
constexpr double epsilon = 1e-6;

QPointF point(const StationPosition& p) { return QPointF(p.x, p.y); }
StationPosition position(const QPointF& p) { return StationPosition{p.x(), p.y()}; }
double distance(const StationPosition& a, const StationPosition& b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}
bool fail(std::string& error, const QString& message) {
    error = message.toUtf8().toStdString();
    return false;
}
QString text(const std::string& value) { return QString::fromUtf8(value.c_str()); }

bool validate_draft(const LineDraftRequest& request, std::vector<LineDraftStation>& stations,
                    std::vector<double>& lengths, std::string& error) {
    if (!polyline_lengths(request.points, lengths))
        return fail(error, QStringLiteral("请绘制至少两个不同的折点，且相邻折点不能重合。"));
    stations = request.stations;
    for (const auto& station : stations) {
        if (!std::isfinite(station.offset) || station.offset < 0 || station.offset > lengths.back())
            return fail(error, QStringLiteral("草稿站点的位置不在折线上。"));
    }
    std::sort(stations.begin(), stations.end(), [](const auto& a, const auto& b) {
        return a.offset < b.offset;
    });
    if (stations.size() < 2)
        return fail(error, QStringLiteral("请使用“添加站点”，至少设置两个不同站点。"));
    if (stations.front().offset > epsilon || lengths.back() - stations.back().offset > epsilon)
        return fail(error, QStringLiteral("线路起点和终点都需要添加站点；折点不会自动成为站点。"));
    for (std::size_t i = 1; i < stations.size(); ++i) {
        if (stations[i].offset - stations[i - 1].offset < epsilon)
            return fail(error, QStringLiteral("同一位置不能重复添加站点。"));
    }
    return true;
}
}  // namespace

bool polyline_lengths(const std::vector<StationPosition>& points, std::vector<double>& lengths) {
    if (points.size() < 2) return false;
    std::vector<double> result(points.size(), 0);
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (!std::isfinite(points[i].x) || !std::isfinite(points[i].y)) return false;
        if (i == 0) continue;
        const double step = distance(points[i - 1], points[i]);
        result[i] = result[i - 1] + step;
        if (!std::isfinite(result[i]) || step < epsilon) return false;
    }
    lengths = std::move(result);
    return true;
}

bool polyline_position(const std::vector<StationPosition>& points, double offset,
                        StationPosition& result) {
    std::vector<double> lengths;
    if (!polyline_lengths(points, lengths) || !std::isfinite(offset) ||
        offset < 0 || offset > lengths.back()) return false;
    auto next = std::upper_bound(lengths.begin(), lengths.end(), offset);
    const std::size_t i = next == lengths.end() ? lengths.size() - 1 :
        static_cast<std::size_t>(next - lengths.begin());
    const double ratio = (offset - lengths[i - 1]) / (lengths[i] - lengths[i - 1]);
    result = position(point(points[i - 1]) + (point(points[i]) - point(points[i - 1])) * ratio);
    return true;
}

// 先构建候选数据，所有校验成功后才替换调用者的内存网络。
bool insert_custom_line(MetroNetwork& network, MetroViewState& viewState,
                        const LineDraftRequest& request, std::string& error) {
    const std::string name = text(request.name).trimmed().toUtf8().toStdString();
    if (name.empty()) return fail(error, QStringLiteral("线路名称不能为空。"));
    for (const auto& line : network.lines) {
        if (line.name == name) return fail(error, QStringLiteral("线路名称已存在。"));
    }
    if (network.lines.size() >= static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        network.stations.size() + request.stations.size() >=
            static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return fail(error, QStringLiteral("线路或站点数量超出编号范围。"));
    if (viewState.positions.size() != network.stations.size() || network.adj.size() != network.stations.size())
        return fail(error, QStringLiteral("网络坐标或邻接表不完整。"));
    std::vector<double> lengths;
    std::vector<LineDraftStation> stations;
    if (!validate_draft(request, stations, lengths, error)) return false;
    MetroNetwork updated = network;
    MetroViewState updatedView = viewState;
    Line line{static_cast<int>(network.lines.size()), name, {}};
    LineGeometry geometry;
    geometry.lineId = line.id;
    geometry.points = request.points;
    std::set<int> seen;
    for (const auto& station : stations) {
        StationPosition at;
        if (!polyline_position(request.points, station.offset, at))
            return fail(error, QStringLiteral("无法计算站点在折线上的位置。"));
        int id = station.existingStationId;
        if (id >= 0) {
            if (static_cast<std::size_t>(id) >= network.stations.size() ||
                distance(viewState.positions[id], at) > epsilon)
                return fail(error, QStringLiteral("已有站点必须位于绘制的折线上，请将折点吸附到该站点。"));
        } else {
            if (id != -1) return fail(error, QStringLiteral("已有站点编号无效。"));
            const std::string stationName = text(station.name).trimmed().toUtf8().toStdString();
            if (stationName.empty() || updated.stationIdByName.count(stationName))
                return fail(error, QStringLiteral("新站名称不能为空，也不能与已有站点重复。"));
            id = static_cast<int>(updated.stations.size());
            updated.stations.push_back(Station{id, stationName});
            updated.stationIdByName[stationName] = id;
            updated.adj.emplace_back();
            updatedView.positions.push_back(at);
        }
        if (!seen.insert(id).second)
            return fail(error, QStringLiteral("同一线路不能重复使用同一个站点。"));
        line.stationIds.push_back(id);
        geometry.stationOffsets.push_back(station.offset);
    }
    for (std::size_t i = 1; i < line.stationIds.size(); ++i) {
        const int a = line.stationIds[i - 1], b = line.stationIds[i];
        updated.adj[a].push_back(Edge{b, line.id});
        updated.adj[b].push_back(Edge{a, line.id});
    }
    updated.lines.push_back(std::move(line));
    updatedView.lineGeometries.push_back(std::move(geometry));
    updatedView.stations.clear();
    updatedView.segments.clear();
    network = std::move(updated);
    viewState = std::move(updatedView);
    error.clear();
    return true;
}

namespace {
// 控制器只保存草稿；提交回调成功后才结束绘制。无需 Q_OBJECT 或 moc。
class LineDrawingController : public QObject {
public:
    LineDrawingController(QMainWindow& window, QGraphicsView& view, const MetroNetwork& network,
        const MetroViewState& state, QWidget* panel, std::function<void()> showFull,
        LineInsertHandler onInsert)
        : QObject(&view), window(window), view(view), network(network), state(state), panel(panel),
          showFull(std::move(showFull)), onInsert(std::move(onInsert)) {
        // 直接覆盖在视图上，不加入主窗口布局，避免工具条挤压地铁画布。
        // 以 view 为父控件，地图滚动也不会带动工具条移动。
        toolbar = new QToolBar(QStringLiteral("绘制自定义线路"), &view);
        toolbar->setObjectName("lineDrawingToolbar");
        toolbar->setMovable(false);
        toolbar->setFloatable(false);
        toolbar->setOrientation(Qt::Vertical);
        toolbar->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        // 使用左对齐的文字按钮，仍由原 QAction 管理启用状态和站点放置模式。
        const auto addButton = [this](const QString& label, const char* actionName,
                                      const char* buttonName) {
            QAction* action = new QAction(label, toolbar);
            action->setObjectName(actionName);
            QPushButton* button = new QPushButton(label, toolbar);
            button->setObjectName(buttonName);
            button->setAutoDefault(false);
            button->setCursor(Qt::PointingHandCursor);
            button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            const auto sync = [action, button]() {
                button->setText(action->text());
                button->setEnabled(action->isEnabled());
                button->setCheckable(action->isCheckable());
                button->setChecked(action->isChecked());
            };
            connect(action, &QAction::changed, button, sync);
            connect(button, &QPushButton::clicked, action, [action]() { action->trigger(); });
            toolbar->addWidget(button);
            sync();
            return action;
        };
        undo = addButton(QStringLiteral("撤销当前步"), "undoLineStepAction", "undoLineStepButton");
        QAction* exit = addButton(QStringLiteral("退出绘制（不保存）"),
            "cancelLineDrawingAction", "cancelLineDrawingButton");
        QAction* finish = addButton(QStringLiteral("完成绘制"),
            "finishLineDrawingAction", "finishLineDrawingButton");
        addStation = addButton(QStringLiteral("添加站点"),
            "placeLineStationAction", "placeLineStationButton");
        addStation->setCheckable(true);
        toolbar->setStyleSheet(
            "QToolBar{background:white;border:none;padding:0;spacing:4px;}"
            "QPushButton{background:white;color:#3679b6;border:none;"
            "border-left:3px solid transparent;border-radius:0;text-align:left;"
            "padding:7px 12px 7px 8px;min-height:24px;font-size:16px;}"
            "QPushButton:hover{color:#245e96;}"
            "QPushButton:pressed{color:#303b44;}"
            "QPushButton:checked{color:#303b44;font-weight:600;border-left-color:#303b44;}"
            "QPushButton:disabled{color:#a6b3bf;}");
        toolbar->hide();
        connect(undo, &QAction::triggered, this, [this] {
            if (history.empty()) return;
            draft = std::move(history.back());
            history.pop_back();
            preview = false;
            redraw();
            hint();
        });
        connect(exit, &QAction::triggered, this, [this] { stop(false); });
        connect(finish, &QAction::triggered, this, [this] { complete(); });
        connect(addStation, &QAction::toggled, this, [this] { preview = false; redraw(); hint(); });
        // 应用级过滤可覆盖工具栏拿到焦点的情况；模态输入框中的 Esc 仍只关闭输入框。
        qApp->installEventFilter(this);
        connect(view.scene(), &QObject::destroyed, this, [this] { drawing = nullptr; });
    }

    void start() {
        if (active) return;
        draft = LineDraftRequest();
        history.clear();
        // 在进入模式前复位，避免 toggled 信号提前发出一次绘制提示。
        addStation->setChecked(false);
        active = true;
        view.setProperty("lineDrawingActive", true);
        oldDragMode = view.dragMode();
        oldCursor = view.viewport()->cursor();
        oldMouseTracking = view.viewport()->hasMouseTracking();
        panelWasVisible = panel && panel->isVisible();
        if (panel) panel->hide();
        toolbar->show();
        toolbar->adjustSize();
        toolbar->move(view.viewport()->pos() + QPoint(16, 16));
        toolbar->raise();
        view.setDragMode(QGraphicsView::NoDrag);
        view.viewport()->setCursor(Qt::CrossCursor);
        view.viewport()->setMouseTracking(true);
        view.setFocus();
        if (showFull) showFull();
        redraw();
        hint();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (active && event->type() == QEvent::KeyPress && !QApplication::activeModalWidget()) {
            QWidget* target = qobject_cast<QWidget*>(watched);
            if (target && target->window() == &window &&
                static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
                stop(false);
                return true;
            }
        }
        if (!active || watched != view.viewport()) return QObject::eventFilter(watched, event);
        if (event->type() == QEvent::ContextMenu || event->type() == QEvent::MouseButtonDblClick)
            return true;
        if (event->type() == QEvent::MouseButtonPress) {
            QMouseEvent* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() != Qt::LeftButton) return true;
            if (addStation->isChecked()) place_station(mouse->pos());
            else append_point(mouse->pos());
            return true;
        }
        if (event->type() == QEvent::MouseButtonRelease) return true;
        if (event->type() == QEvent::MouseMove) {
            QMouseEvent* mouse = static_cast<QMouseEvent*>(event);
            preview = !addStation->isChecked() && !draft.points.empty();
            previewPoint = snap(mouse->pos());
            redraw();
            return true;
        }
        if (event->type() == QEvent::Leave) { preview = false; redraw(); }
        return QObject::eventFilter(watched, event);
    }

private:
    QMainWindow& window;
    QGraphicsView& view;
    const MetroNetwork& network;
    const MetroViewState& state;
    QWidget* panel;
    std::function<void()> showFull;
    LineInsertHandler onInsert;
    QToolBar* toolbar = nullptr;
    QAction* undo = nullptr;
    QAction* addStation = nullptr;
    QGraphicsItemGroup* drawing = nullptr;
    LineDraftRequest draft;
    std::vector<LineDraftRequest> history;
    bool active = false, preview = false, panelWasVisible = false, oldMouseTracking = false;
    StationPosition previewPoint;
    QGraphicsView::DragMode oldDragMode = QGraphicsView::ScrollHandDrag;
    QCursor oldCursor;

    // 标记仅在当前提示发出期间有效，普通网络、查询和插站提示不会被误收。
    void show_hint(const QString& message) {
        QStatusBar* status = window.statusBar();
        const QVariant previous = status->property("customLineHint");
        status->setProperty("customLineHint", true);
        status->showMessage(message);
        status->setProperty("customLineHint", previous);
    }

    void hint() {
        if (!active) return;
        show_hint(addStation->isChecked()
            ? QStringLiteral("添加站点：点击草稿折线上的位置，输入新站名或确认已有站名；再次点击“添加站点”继续绘线。")
            : QStringLiteral("绘制线路：左键添加折点（靠近已有站点会吸附），滚轮缩放；添加站点后才能参与查询。Esc 退出，不保存。"));
    }

    StationPosition snap(const QPoint& at) const {
        int nearest = -1;
        double best = 10;
        for (std::size_t i = 0; i < state.positions.size(); ++i) {
            const QPointF screen = view.viewportTransform().map(point(state.positions[i]));
            const double d = QLineF(screen, QPointF(at)).length();
            if (d < best) { best = d; nearest = static_cast<int>(i); }
        }
        return nearest >= 0 ? state.positions[nearest] : position(view.mapToScene(at));
    }

    void append_point(const QPoint& at) {
        const StationPosition p = snap(at);
        if (!draft.points.empty() && distance(draft.points.back(), p) < epsilon) return;
        history.push_back(draft);
        draft.points.push_back(p);
        preview = false;
        redraw();
    }

    void clear_drawing() { delete drawing; drawing = nullptr; }

    void redraw() {
        clear_drawing();
        if (!active || !view.scene()) return;
        drawing = new QGraphicsItemGroup;
        drawing->setData(0, "lineDraft");
        drawing->setZValue(100);
        drawing->setHandlesChildEvents(false);
        view.scene()->addItem(drawing);
        if (!draft.points.empty()) {
            QPainterPath path(point(draft.points.front()));
            for (std::size_t i = 1; i < draft.points.size(); ++i) path.lineTo(point(draft.points[i]));
            QGraphicsPathItem* line = new QGraphicsPathItem(path, drawing);
            line->setPen(QPen(QColor("#287bb5"), 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            line->setData(0, "draftPolyline");
            line->setAcceptedMouseButtons(Qt::NoButton);
            if (preview) {
                QGraphicsLineItem* ghost = new QGraphicsLineItem(QLineF(point(draft.points.back()), point(previewPoint)), drawing);
                ghost->setPen(QPen(QColor("#287bb5"), 2, Qt::DashLine));
                ghost->setAcceptedMouseButtons(Qt::NoButton);
            }
        }
        for (const auto& p : draft.points) {
            QGraphicsRectItem* mark = new QGraphicsRectItem(-3, -3, 6, 6, drawing);
            mark->setPos(point(p));
            mark->setPen(QPen(QColor("#287bb5")));
            mark->setBrush(Qt::white);
            mark->setFlag(QGraphicsItem::ItemIgnoresTransformations);
            mark->setAcceptedMouseButtons(Qt::NoButton);
        }
        for (const auto& station : draft.stations) {
            StationPosition at;
            if (!polyline_position(draft.points, station.offset, at)) continue;
            QGraphicsEllipseItem* mark = new QGraphicsEllipseItem(-6, -6, 12, 12, drawing);
            mark->setPos(point(at));
            mark->setPen(QPen(QColor("#19764b"), 2));
            mark->setBrush(Qt::white);
            mark->setFlag(QGraphicsItem::ItemIgnoresTransformations);
            mark->setAcceptedMouseButtons(Qt::NoButton);
            QGraphicsSimpleTextItem* label = new QGraphicsSimpleTextItem(
                station.existingStationId >= 0 ? text(network.stations[station.existingStationId].name) : text(station.name), mark);
            label->setBrush(QColor("#19764b"));
            label->setPos(9, -20);
            label->setAcceptedMouseButtons(Qt::NoButton);
        }
        undo->setEnabled(!history.empty());
    }

    void place_station(const QPoint& at) {
        std::vector<double> lengths;
        if (!polyline_lengths(draft.points, lengths)) {
            show_hint(QStringLiteral("请先绘制至少一段线路，再添加站点。"));
            return;
        }
        double best = 9, offset = -1;
        for (std::size_t i = 1; i < draft.points.size(); ++i) {
            const QPointF a = view.viewportTransform().map(point(draft.points[i - 1]));
            const QPointF b = view.viewportTransform().map(point(draft.points[i]));
            const QPointF delta = b - a;
            const double square = QPointF::dotProduct(delta, delta);
            if (square < epsilon) continue;
            const double t = qBound(0.0, QPointF::dotProduct(QPointF(at) - a, delta) / square, 1.0);
            const double d = QLineF(QPointF(at), a + delta * t).length();
            if (d < best) { best = d; offset = lengths[i - 1] + t * (lengths[i] - lengths[i - 1]); }
        }
        if (offset < 0) {
            show_hint(QStringLiteral("请点击蓝色草稿折线，必要时先放大地图。"));
            return;
        }
        // 折点的小方块提供精确落点，避免屏幕像素取整导致端点无法通过校验。
        for (std::size_t i = 0; i < draft.points.size(); ++i) {
            if (QLineF(view.viewportTransform().map(point(draft.points[i])), QPointF(at)).length() <= 8) {
                offset = lengths[i];
                break;
            }
        }
        for (const auto& station : draft.stations) {
            if (std::abs(station.offset - offset) < epsilon) {
                show_hint(QStringLiteral("该位置已经添加站点。"));
                return;
            }
        }
        StationPosition p;
        if (!polyline_position(draft.points, offset, p)) return;
        QStringList names;
        QString defaultName;
        for (const auto& station : network.stations) {
            names.push_back(text(station.name));
            if (distance(state.positions[station.id], p) < epsilon) defaultName = text(station.name);
        }
        QInputDialog dialog(&window);
        dialog.setObjectName("lineStationDialog");
        dialog.setWindowTitle(QStringLiteral("添加线路站点"));
        dialog.setLabelText(QStringLiteral("输入新站名，或确认位于此处的已有站点（共用为换乘站）："));
        dialog.setTextValue(defaultName);
        dialog.setOkButtonText(QStringLiteral("添加"));
        dialog.setCancelButtonText(QStringLiteral("取消"));
        QLineEdit* input = dialog.findChild<QLineEdit*>();
        if (input) {
            input->setObjectName("lineStationName");
            QCompleter* completer = new QCompleter(names, input);
            completer->setFilterMode(Qt::MatchContains);
            completer->setCaseSensitivity(Qt::CaseInsensitive);
            input->setCompleter(completer);
        }
        if (dialog.exec() != QDialog::Accepted) return;
        LineDraftStation station;
        station.name = dialog.textValue().trimmed().toUtf8().toStdString();
        station.offset = offset;
        if (station.name.empty()) { show_hint(QStringLiteral("站名不能为空。")); return; }
        const auto found = network.stationIdByName.find(station.name);
        if (found != network.stationIdByName.end()) {
            station.existingStationId = found->second;
            if (distance(state.positions[station.existingStationId], p) > epsilon) {
                show_hint(QStringLiteral("该已有站点不在此位置，请将折线吸附到该站点，再点击其折点添加。"));
                return;
            }
        }
        for (const auto& existing : draft.stations) {
            if (existing.name == station.name) { show_hint(QStringLiteral("此线路已包含该站点。")); return; }
        }
        history.push_back(draft);
        draft.stations.push_back(station);
        redraw();
        hint();
    }

    void complete() {
        if (!active) return;
        std::vector<LineDraftStation> stations;
        std::vector<double> lengths;
        std::string error;
        if (!validate_draft(draft, stations, lengths, error)) {
            show_hint(text(error));
            return;
        }
        QInputDialog dialog(&window);
        dialog.setObjectName("lineNameDialog");
        dialog.setWindowTitle(QStringLiteral("完成绘制"));
        dialog.setLabelText(QStringLiteral("线路名称（仅本次运行有效）："));
        dialog.setTextValue(QString());
        dialog.setOkButtonText(QStringLiteral("确定添加"));
        dialog.setCancelButtonText(QStringLiteral("返回绘制"));
        if (dialog.exec() != QDialog::Accepted) return;
        draft.name = dialog.textValue().trimmed().toUtf8().toStdString();
        // draw_network 成功时会清空场景，先释放草稿图元，防止悬空指针。
        clear_drawing();
        if (!onInsert || !onInsert(draft, error)) {
            redraw();
            show_hint(error.empty() ? QStringLiteral("新增线路尚未接入。") : text(error));
            return;
        }
        stop(true);
    }

    void stop(bool saved) {
        if (!active) return;
        clear_drawing();
        active = false;
        preview = false;
        view.setProperty("lineDrawingActive", false);
        draft = LineDraftRequest();
        history.clear();
        toolbar->hide();
        view.setDragMode(oldDragMode);
        view.viewport()->setCursor(oldCursor);
        view.viewport()->setMouseTracking(oldMouseTracking);
        if (panel && panelWasVisible) { panel->show(); panel->move(16, 16); panel->raise(); }
        view.setFocus();
        if (showFull) showFull();
        show_hint(saved ? QStringLiteral("自定义线路已添加，仅本次运行有效，可在路线查询中使用。")
            : QStringLiteral("已退出绘制，草稿未保存。"));
    }
};
}  // namespace

std::function<void()> install_line_drawing(QMainWindow& window, QGraphicsView& view,
    const MetroNetwork& network, const MetroViewState& viewState, QWidget* stationPanel,
    const std::function<void()>& showFullNetwork, const LineInsertHandler& onInsert) {
    LineDrawingController* controller = new LineDrawingController(window, view, network,
        viewState, stationPanel, showFullNetwork, onInsert);
    return [controller] { controller->start(); };
}
