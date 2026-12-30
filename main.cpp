#include "metro_data.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDynamicPropertyChangeEvent>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLabel>
#include <QMainWindow>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QQueue>
#include <QResizeEvent>
#include <QStatusBar>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>
#include <algorithm>
#include <iostream>
#include <limits>
#include <set>
#include <tuple>
#include <utility>

namespace {

// JSON 数字必须是 int 范围内的非负整数，不能将小数直接截断为编号。
bool read_id(const QJsonValue& value, int& id) {
    if (!value.isDouble()) {
        return false;
    }
    const double number = value.toDouble();
    if (!std::isfinite(number) || number < 0 ||
        number > std::numeric_limits<int>::max() || std::floor(number) != number) {
        return false;
    }
    id = static_cast<int>(number);
    return true;
}

// 优先查找程序旁的数据文件，同时支持从项目根目录或 subway 目录启动。
QString default_network_path() {
    const QStringList candidates = {
        QDir(QCoreApplication::applicationDirPath()).filePath("metro_network.json"),
        QDir::current().filePath("metro_network.json"),
        QDir::current().filePath("subway/metro_network.json")
    };
    for (const QString& path : candidates) {
        if (QFileInfo(path).isFile()) {
            return path;
        }
    }
    return candidates.front();
}

// 线网浏览窗口：左键拖动、滚轮缩放、双击恢复全图。
class NetworkView : public QGraphicsView {
public:
    explicit NetworkView(QGraphicsScene* scene, QWidget* parent = nullptr)
        : QGraphicsView(scene, parent) {
        setObjectName("networkView");
        setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        setDragMode(QGraphicsView::ScrollHandDrag);
        setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
        setResizeAnchor(QGraphicsView::AnchorViewCenter);
        setBackgroundBrush(Qt::white);
    }

    void show_full_network() {
        if (!scene() || scene()->sceneRect().isEmpty()) {
            return;
        }
        // fitInView 可能改变滚动条状态，暂时关闭自动适配以避免递归。
        fitWholeNetwork = false;
        setSceneRect(scene()->sceneRect());
        fitInView(scene()->sceneRect(), Qt::KeepAspectRatio);
        centerOn(scene()->sceneRect().center());
        fitWholeNetwork = true;
    }

    void show_route() {
        QRectF bounds;
        for (QGraphicsItem* item : scene()->items()) {
            if (item->isVisible()) {
                bounds = bounds.united(item->sceneBoundingRect());
            }
        }
        if (bounds.isEmpty()) {
            return;
        }
        fitWholeNetwork = false;
        bounds.adjust(-50, -50, 50, 50);
        QRectF available = QRectF(viewport()->rect()).adjusted(16, 16, -32, -32);
        QWidget* panel = viewport()->findChild<QWidget*>("stationPanel", Qt::FindDirectChildrenOnly);
        if (panel && panel->isVisible() && panel->width() > 64) {
            available.setLeft(panel->geometry().right() + 20);
        }
        const qreal factor = qBound(qreal(0.03),
            std::min(available.width() / bounds.width(), available.height() / bounds.height()),
            qreal(2));
        // 给边缘路线留出平移余量，避免视图边界限制路线移到面板右侧。
        const qreal marginX = viewport()->width() / factor;
        const qreal marginY = viewport()->height() / factor;
        setSceneRect(scene()->sceneRect().united(bounds)
                     .adjusted(-marginX, -marginY, marginX, marginY));
        resetTransform();
        scale(factor, factor);
        const QPointF shift = (available.center() - QPointF(viewport()->rect().center())) / factor;
        centerOn(bounds.center() - shift);
    }

    void set_full_network_handler(const std::function<void()>& handler) {
        restoreNetwork = handler;
    }

protected:
    void scrollContentsBy(int dx, int dy) override {
        QGraphicsView::scrollContentsBy(dx, dy);
        // 视口滚动可能移动它的子控件，将查询面板固定回左上角。
        QWidget* panel = viewport()->findChild<QWidget*>("stationPanel", Qt::FindDirectChildrenOnly);
        if (panel) {
            panel->move(16, 16);
        }
    }

    void wheelEvent(QWheelEvent* event) override {
        int delta = event->angleDelta().y();
        if (delta == 0) {
            delta = event->pixelDelta().y();
        }
        if (delta == 0) {
            QGraphicsView::wheelEvent(event);
            return;
        }
        const qreal currentScale = transform().m11();
        const qreal factor = std::pow(1.0015, qBound(-1200, delta, 1200));
        const qreal targetScale = qBound(qreal(0.03), currentScale * factor, qreal(8));
        fitWholeNetwork = false;
        scale(targetScale / currentScale, targetScale / currentScale);
        event->accept();
    }

    void resizeEvent(QResizeEvent* event) override {
        QGraphicsView::resizeEvent(event);
        if (fitWholeNetwork) {
            show_full_network();
        }
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            if (restoreNetwork) {
                restoreNetwork();
            }
            show_full_network();
            event->accept();
            return;
        }
        QGraphicsView::mouseDoubleClickEvent(event);
    }

private:
    bool fitWholeNetwork = true;
    std::function<void()> restoreNetwork;
};

// 统一显示底部提示，仅对新增自定义线路标记的提示弹窗。
class StatusHintController : public QObject {
public:
    explicit StatusHintController(QMainWindow& window)
        : QObject(&window), window(window), bar(*window.statusBar()) {
        QWidget* row = new QWidget(&bar);
        row->setObjectName("statusHintPanel");
        QHBoxLayout* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(12);
        enabled = new QCheckBox(row);
        enabled->setObjectName("statusHintPopupCheckBox");
        QSizePolicy checkboxPolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        checkboxPolicy.setRetainSizeWhenHidden(true);
        enabled->setSizePolicy(checkboxPolicy);
        enabled->setToolTip(QStringLiteral("勾选后，仅新增自定义线路的提示变化时弹窗"));
        enabled->setAccessibleName(QStringLiteral("新增自定义线路提示弹窗"));
        enabled->setChecked(true);
        drawingView = window.centralWidget();
        enabled->setVisible(drawingView && drawingView->property("lineDrawingActive").toBool());
        label = new QLabel(row);
        label->setObjectName("statusHintText");
        label->setTextFormat(Qt::PlainText);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        layout->addWidget(enabled);
        layout->addWidget(label, 1);
        // 使用永久区域，避免 showMessage 隐藏提示行。
        bar.addPermanentWidget(row, 1);
        bar.setStyleSheet("QStatusBar::item{border:none;}");

        dispatch = new QTimer(this);
        dispatch->setSingleShot(true);
        connect(dispatch, &QTimer::timeout, this, [this]() { show_next(); });
        connect(&bar, &QStatusBar::messageChanged, this, [this](const QString& message) {
            label->setText(message);
            label->setToolTip(message);
            if (stopping || !enabled->isChecked() || message.isEmpty() ||
                !bar.property("customLineHint").toBool()) return;
            pending.enqueue(message);
            schedule();
        });
        connect(enabled, &QCheckBox::toggled, this, [this](bool checked) {
            if (checked) return;
            pending.clear();
            dispatch->stop();
            if (dialog) dialog->reject();
        });
        window.installEventFilter(this);
        if (drawingView) drawingView->installEventFilter(this);
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this]() { stop(); });
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == &window && event->type() == QEvent::Close) stop();
        if (drawingView && watched == drawingView.data() &&
            event->type() == QEvent::DynamicPropertyChange) {
            const auto* change = static_cast<QDynamicPropertyChangeEvent*>(event);
            if (change->propertyName() == "lineDrawingActive") {
                enabled->setVisible(drawingView->property("lineDrawingActive").toBool());
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QMainWindow& window;
    QStatusBar& bar;
    QPointer<QWidget> drawingView;
    QCheckBox* enabled = nullptr;
    QLabel* label = nullptr;
    QTimer* dispatch = nullptr;
    QPointer<QDialog> dialog;
    QQueue<QString> pending;
    bool stopping = false;

    void schedule() {
        if (!stopping && !dialog && !pending.isEmpty() && !dispatch->isActive()) dispatch->start(0);
    }

    void show_next() {
        if (stopping || !enabled->isChecked() || dialog || pending.isEmpty()) return;
        // 等主窗口显示或其他输入框关闭后再弹出，避免重叠、抢焦点和嵌套事件循环。
        if (!window.isVisible() || QApplication::activeModalWidget()) {
            dispatch->start(100);
            return;
        }
        dialog = new QDialog(&window);
        dialog->setObjectName("statusHintDialog");
        dialog->setWindowTitle(QStringLiteral("提示"));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setMinimumWidth(360);
        QVBoxLayout* layout = new QVBoxLayout(dialog);
        layout->setContentsMargins(20, 18, 20, 16);
        layout->setSpacing(16);
        QLabel* message = new QLabel(pending.dequeue(), dialog);
        message->setObjectName("statusHintDialogText");
        message->setTextFormat(Qt::PlainText);
        message->setWordWrap(true);
        message->setMaximumWidth(520);
        layout->addWidget(message);
        QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, dialog);
        buttons->setCenterButtons(true);
        QPushButton* confirm = buttons->button(QDialogButtonBox::Ok);
        confirm->setObjectName("confirmStatusHintButton");
        confirm->setText(QStringLiteral("确定"));
        confirm->setDefault(true);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
        connect(dialog, &QDialog::finished, this, [this](int) {
            dialog = nullptr;
            schedule();
        });
        // open 非阻塞；连续变化的提示由队列依次显示，不打断当前操作的状态更新。
        dialog->open();
    }

    void stop() {
        stopping = true;
        pending.clear();
        dispatch->stop();
        if (dialog) dialog->reject();
    }
};

}  // namespace

// filePath 和 error 使用 UTF-8；只有全部读取成功后才更新 network。
bool load_metro_network(const std::string& filePath, MetroNetwork& network,
                        std::string& error) {
    const auto fail = [&error](const QString& message) {
        error = message.toUtf8().toStdString();
        return false;
    };

    QFile file(QString::fromUtf8(filePath.c_str()));
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(QStringLiteral("无法打开数据文件：%1；%2")
                    .arg(file.fileName()).arg(file.errorString()));
    }
    const QByteArray contents = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        return fail(QStringLiteral("读取数据文件失败：%1").arg(file.errorString()));
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(contents, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(QStringLiteral("JSON 格式错误（字节位置 %1）：%2")
                    .arg(parseError.offset).arg(parseError.errorString()));
    }
    if (!document.isObject()) {
        return fail(QStringLiteral("JSON 最外层必须是对象。"));
    }

    const QJsonObject root = document.object();
    if (!root.value("stations").isArray() || !root.value("lines").isArray()) {
        return fail(QStringLiteral("JSON 必须包含 stations 和 lines 两个数组。"));
    }
    const QJsonArray stationArray = root.value("stations").toArray();
    const QJsonArray lineArray = root.value("lines").toArray();
    if (stationArray.size() > std::numeric_limits<int>::max() ||
        lineArray.size() > std::numeric_limits<int>::max()) {
        return fail(QStringLiteral("站点或线路数量超出编号范围。"));
    }

    MetroNetwork loaded;
    loaded.stations.reserve(stationArray.size());
    loaded.lines.reserve(lineArray.size());

    for (int i = 0; i < stationArray.size(); ++i) {
        if (!stationArray.at(i).isObject()) {
            return fail(QStringLiteral("stations[%1] 必须是对象。").arg(i));
        }
        const QJsonObject object = stationArray.at(i).toObject();
        int id;
        if (!read_id(object.value("id"), id) || id != i) {
            return fail(QStringLiteral("stations[%1] 的 id 必须等于数组下标 %1。")
                        .arg(i));
        }
        if (!object.value("name").isString() ||
            object.value("name").toString().trimmed().isEmpty()) {
            return fail(QStringLiteral("stations[%1] 的 name 必须是非空字符串。")
                        .arg(i));
        }
        const std::string name = object.value("name").toString().toUtf8().toStdString();
        if (!loaded.stationIdByName.emplace(name, id).second) {
            return fail(QStringLiteral("站名重复：%1。独立同名站需要添加线路标识。")
                        .arg(object.value("name").toString()));
        }
        loaded.stations.push_back(Station{id, name});
    }

    std::set<std::string> lineNames;
    for (int i = 0; i < lineArray.size(); ++i) {
        if (!lineArray.at(i).isObject()) {
            return fail(QStringLiteral("lines[%1] 必须是对象。").arg(i));
        }
        const QJsonObject object = lineArray.at(i).toObject();
        int id;
        if (!read_id(object.value("id"), id) || id != i) {
            return fail(QStringLiteral("lines[%1] 的 id 必须等于数组下标 %1。")
                        .arg(i));
        }
        if (!object.value("name").isString() ||
            object.value("name").toString().trimmed().isEmpty()) {
            return fail(QStringLiteral("lines[%1] 的 name 必须是非空字符串。")
                        .arg(i));
        }
        const std::string name = object.value("name").toString().toUtf8().toStdString();
        if (!lineNames.insert(name).second) {
            return fail(QStringLiteral("线路名称重复：%1。")
                        .arg(object.value("name").toString()));
        }
        if (!object.value("stationIds").isArray()) {
            return fail(QStringLiteral("lines[%1] 的 stationIds 必须是数组。").arg(i));
        }
        const QJsonArray stationIds = object.value("stationIds").toArray();
        if (stationIds.size() < 2) {
            return fail(QStringLiteral("lines[%1] 至少需要两个站点。").arg(i));
        }

        Line line;
        line.id = id;
        line.name = name;
        line.stationIds.reserve(stationIds.size());
        for (int j = 0; j < stationIds.size(); ++j) {
            int stationId;
            if (!read_id(stationIds.at(j), stationId) ||
                static_cast<std::size_t>(stationId) >= loaded.stations.size()) {
                return fail(QStringLiteral("lines[%1].stationIds[%2] 引用了无效站点。")
                            .arg(i).arg(j));
            }
            if (!line.stationIds.empty() && line.stationIds.back() == stationId) {
                return fail(QStringLiteral("lines[%1] 存在连续重复的站点 %2。")
                            .arg(i).arg(stationId));
            }
            line.stationIds.push_back(stationId);
        }
        loaded.lines.push_back(std::move(line));
    }

    loaded.adj.resize(loaded.stations.size());
    for (const Line& line : loaded.lines) {
        // 仅在同一条线路内去重，保留同一站对上不同线路的边。
        std::set<std::pair<int, int>> addedEdges;
        for (std::size_t i = 1; i < line.stationIds.size(); ++i) {
            const int a = line.stationIds[i - 1];
            const int b = line.stationIds[i];
            const std::pair<int, int> key = (a < b)
                ? std::make_pair(a, b) : std::make_pair(b, a);
            if (addedEdges.insert(key).second) {
                loaded.adj[a].push_back(Edge{b, line.id});
                loaded.adj[b].push_back(Edge{a, line.id});
            }
        }
    }

    network = std::move(loaded);
    error.clear();
    return true;
}

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    const QStringList arguments = app.arguments();
    if (arguments.size() > 2) {
        std::cerr << "用法：程序名 [metro_network.json 的路径]" << std::endl;
        return 1;
    }
    const QString filePath = (arguments.size() == 2)
        ? arguments.at(1) : default_network_path();

    MetroNetwork network;
    std::string error;
    if (!load_metro_network(filePath.toUtf8().toStdString(), network, error)) {
        std::cerr << error << std::endl;
        QMessageBox::critical(nullptr, QStringLiteral("地铁数据加载失败"),
                              QString::fromUtf8(error.c_str()));
        return 1;
    }

    QMainWindow window;
    window.setObjectName("metroNetworkWindow");
    window.setWindowTitle(QStringLiteral("上海地铁网络"));
    window.resize(1280, 900);
    window.setMinimumSize(800, 600);

    QGraphicsScene* scene = new QGraphicsScene(&window);
    MetroViewState viewState;
    if (!draw_network(network, filePath.toUtf8().toStdString(), viewState, *scene, error)) {
        std::cerr << error << std::endl;
        QMessageBox::critical(&window, QStringLiteral("地铁网络绘制失败"),
                              QString::fromUtf8(error.c_str()));
        return 1;
    }

    NetworkView* view = new NetworkView(scene, &window);
    window.setCentralWidget(view);
    new StatusHintController(window);
    const auto showNetworkStatus = [&window, &network]() {
        window.statusBar()->showMessage(
            QStringLiteral("%1 个站点  |  %2 条线路  |  滚轮缩放，左键拖动，双击恢复全图")
                .arg(static_cast<qulonglong>(network.stations.size()))
                .arg(static_cast<qulonglong>(network.lines.size())));
    };
    showNetworkStatus();
    const auto restoreNetwork = [&viewState, scene, showNetworkStatus]() {
        for (StationViewState& state : viewState.stations) {
            state.visible = true;
        }
        for (SegmentViewState& state : viewState.segments) {
            state.visible = true;
        }
        update_network_visibility(viewState, *scene);
        showNetworkStatus();
    };
    view->set_full_network_handler(restoreNetwork);

    QWidget* stationPanel = nullptr;
    std::function<void()> startLineDrawing;
    const StationInsertHandler addStation = [&network, &viewState, &stationPanel,
        scene, view, filePath, showNetworkStatus](const StationInsertRequest& request, std::string& addError) {
        // 候选网络完成插入及绘图后才提交，失败时保留原网络和场景。
        MetroNetwork updated = network;
        MetroViewState updatedView = viewState;
        if (!insert_station(updated, updatedView, request, addError)) return false;
        if (!draw_network(updated, filePath.toUtf8().toStdString(), updatedView, *scene, addError)) return false;
        network = std::move(updated);
        viewState = std::move(updatedView);
        refresh_station_panel(stationPanel);
        view->show_full_network();
        showNetworkStatus();
        return true;
    };
    stationPanel = create_station_panel(
        network, view->viewport(),
        [&network, restoreNetwork, view, &window](const RouteQuery& query,
            RouteSortMethod method, std::vector<RouteResult>& options, std::string& queryError) {
            options = find_route_options(network, query, method, queryError);
            if (options.empty()) return false;
            restoreNetwork();
            view->show_full_network();
            window.statusBar()->showMessage(QStringLiteral("找到 %1 个方案，请点击列表中的方案查看路线。")
                .arg(static_cast<int>(options.size())));
            return true;
        },
        [&network, &viewState, scene, view, &window](const RouteQuery& query,
            RouteSortMethod method, const RouteResult& result) {
            const std::set<int> stations(result.stationIds.begin(), result.stationIds.end());
            std::set<std::tuple<int, int, int>> segments;
            for (std::size_t i = 0; i < result.lineIds.size(); ++i) {
                const int a = result.stationIds[i], b = result.stationIds[i + 1];
                segments.emplace(std::min(a, b), std::max(a, b), result.lineIds[i]);
            }
            for (StationViewState& state : viewState.stations) {
                state.visible = stations.count(state.stationId) != 0;
            }
            for (SegmentViewState& state : viewState.segments) {
                state.visible = segments.count(std::make_tuple(
                    state.fromId, state.toId, state.lineId)) != 0;
            }
            update_network_visibility(viewState, *scene);
            view->show_route();
            window.statusBar()->showMessage(
                QStringLiteral("%1 → %2  |  %3  |  乘坐 %4 站，换乘 %5 次  |  双击地图恢复全图")
                    .arg(QString::fromUtf8(network.stations[query.startId].name.c_str()))
                    .arg(QString::fromUtf8(network.stations[query.endId].name.c_str()))
                    .arg(method == RouteSortMethod::FewestStations ? QStringLiteral("站点最少")
                                                                 : QStringLiteral("换乘最少"))
                    .arg(result.stopCount).arg(result.transferCount));
        },
        [&network, &window, addStation]() {
            show_add_station_dialog(network, &window, addStation);
        },
        [&startLineDrawing]() {
            if (startLineDrawing) startLineDrawing();
        });
    const LineInsertHandler addLine = [&network, &viewState, &stationPanel,
        scene, filePath](const LineDraftRequest& request, std::string& addError) {
        MetroNetwork updated = network;
        MetroViewState updatedView = viewState;
        if (!insert_custom_line(updated, updatedView, request, addError)) return false;
        if (!draw_network(updated, filePath.toUtf8().toStdString(), updatedView, *scene, addError)) return false;
        network = std::move(updated);
        viewState = std::move(updatedView);
        refresh_station_panel(stationPanel);
        return true;
    };
    startLineDrawing = install_line_drawing(
        window, *view, network, viewState, stationPanel,
        [restoreNetwork, view]() { restoreNetwork(); view->show_full_network(); }, addLine);
    install_station_context_menu(*view, network, addStation, startLineDrawing);
    stationPanel->move(16, 16);
    stationPanel->show();
    stationPanel->raise();
    window.show();
    QTimer::singleShot(0, view, [view]() { view->show_full_network(); });

    std::cout << "地铁网络加载成功。\n"
              << "数据文件：" << QFileInfo(filePath).absoluteFilePath().toUtf8().constData()
              << "\n站点数量：" << network.stations.size()
              << "\n线路数量：" << network.lines.size() << std::endl;
    return app.exec();
}
