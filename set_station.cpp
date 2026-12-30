#include "metro_data.h"

#include <QAbstractItemView>
#include <QButtonGroup>
#include <QCompleter>
#include <QEvent>
#include <QFormLayout>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QStringList>
#include <QStringListModel>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <utility>

namespace {

class StationSuggestionDelegate : public QStyledItemDelegate {
public:
    explicit StationSuggestionDelegate(QObject* parent) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QSize size = QStyledItemDelegate::sizeHint(option, index);
        size.setHeight(qMax(size.height(), 36));
        return size;
    }
};

class StationPanel : public QWidget {
public:
    StationPanel(const MetroNetwork& network, QWidget* parent,
                 const RouteQueryHandler& onConfirm, const RouteSelectionHandler& onSelect,
                 const std::function<void()>& onAddStation,
                 const std::function<void()>& onAddLine)
        : QWidget(parent), network(network), onConfirm(onConfirm), onSelect(onSelect),
          onAddStation(onAddStation), onAddLine(onAddLine) {
        setObjectName("stationPanel");
        for (const Station& station : network.stations) {
            stationNames.push_back(QString::fromUtf8(station.name.c_str()));
        }
        std::sort(stationNames.begin(), stationNames.end(),
                  [](const QString& a, const QString& b) {
                      return QString::localeAwareCompare(a, b) < 0;
                  });
        build_ui();
        if (parent) parent->installEventFilter(this);
    }

    void refresh_network() {
        stationNames.clear();
        for (const Station& station : network.stations) {
            stationNames.push_back(QString::fromUtf8(station.name.c_str()));
        }
        std::sort(stationNames.begin(), stationNames.end(), [](const QString& a, const QString& b) {
            return QString::localeAwareCompare(a, b) < 0;
        });
        for (QLineEdit* input : {startInput, endInput, viaInput}) {
            input->completer()->popup()->hide();
            auto model = qobject_cast<QStringListModel*>(input->completer()->model());
            if (model) model->setStringList(stationNames);
        }
        clear_routes();
    }

protected:
    bool eventFilter(QObject* object, QEvent* event) override {
        if (object == parentWidget() && event->type() == QEvent::Resize) update_panel_size();
        return QWidget::eventFilter(object, event);
    }

private:
    const MetroNetwork& network;
    RouteQueryHandler onConfirm;
    RouteSelectionHandler onSelect;
    std::function<void()> onAddStation;
    std::function<void()> onAddLine;
    std::vector<RouteResult> routeOptions;
    RouteQuery lastQuery;
    RouteSortMethod lastMethod = RouteSortMethod::FewestStations;
    QStringList stationNames;
    QToolButton* menuButton = nullptr;
    QFrame* body = nullptr;
    QScrollArea* bodyScroll = nullptr;
    QLineEdit* startInput = nullptr;
    QLineEdit* endInput = nullptr;
    QLineEdit* viaInput = nullptr;
    QRadioButton* stationsRadio = nullptr;
    QRadioButton* transfersRadio = nullptr;
    QLabel* errorLabel = nullptr;
    QLabel* resultsTitle = nullptr;
    QListWidget* resultsList = nullptr;

    void build_ui() {
        QVBoxLayout* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(8);
        layout->setSizeConstraint(QLayout::SetFixedSize);

        // 用绘图生成参考图中的蓝色菜单图标，无需额外图片文件。
        QPixmap pixmap(64, 64);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor("#3679b6"), 2.5));
        painter.drawRoundedRect(QRectF(8, 9, 48, 43), 1, 1);
        for (int y : {22, 32, 42}) {
            painter.drawLine(QPointF(16, y), QPointF(48, y));
        }
        painter.end();

        menuButton = new QToolButton(this);
        menuButton->setObjectName("menuToggleButton");
        menuButton->setCheckable(true);
        menuButton->setFixedSize(56, 56);
        menuButton->setIcon(QIcon(pixmap));
        menuButton->setIconSize(QSize(48, 48));
        menuButton->setToolTip(QStringLiteral("展开路线查询面板"));
        menuButton->setAccessibleName(QStringLiteral("展开或收回路线查询面板"));
        menuButton->setStyleSheet(
            "QToolButton {background:white; border:none; border-radius:7px;}"
            "QToolButton:hover, QToolButton:checked {background:#edf5fd;}");
        layout->addWidget(menuButton, 0, Qt::AlignLeft);

        bodyScroll = new QScrollArea(this);
        bodyScroll->setObjectName("stationPanelScroll");
        bodyScroll->setFixedWidth(350);
        bodyScroll->setWidgetResizable(true);
        bodyScroll->setFrameShape(QFrame::NoFrame);
        bodyScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        body = new QFrame;
        body->setObjectName("stationPanelBody");
        body->setStyleSheet(
            "QFrame#stationPanelBody {background:white; border:1px solid #d8e2ed; border-radius:8px;}"
            "QLabel {color:#24384d; border:none; background:transparent; font-size:14px;}"
            "QLineEdit {background:white; color:#24384d; border:1px solid #cbd7e4;"
            "border-radius:5px; min-height:36px; padding:0 9px; font-size:14px;}"
            "QLineEdit:focus {border:1px solid #3679b6;}"
            "QRadioButton {color:#24384d; font-size:14px; spacing:5px;}"
            "QPushButton#confirmRouteButton {background:#3679b6; color:white; border:none;"
            "border-radius:5px; min-height:38px; font-size:15px;}"
            "QPushButton#confirmRouteButton:hover {background:#28649c;}");
        QVBoxLayout* content = new QVBoxLayout(body);
        content->setContentsMargins(18, 16, 18, 18);
        content->setSpacing(14);
        QLabel* title = new QLabel(QStringLiteral("路线查询"), body);
        title->setStyleSheet("font-size:17px; font-weight:600;");
        content->addWidget(title);

        QFormLayout* form = new QFormLayout;
        form->setRowWrapPolicy(QFormLayout::WrapAllRows);
        form->setVerticalSpacing(8);
        startInput = create_station_input("startStationInput", QStringLiteral("请输入起始站"));
        endInput = create_station_input("endStationInput", QStringLiteral("请输入终点站"));
        viaInput = create_station_input("viaStationInput", QStringLiteral("可留空"));
        form->addRow(QStringLiteral("起始站"), startInput);
        form->addRow(QStringLiteral("终点站"), endInput);
        form->addRow(QStringLiteral("途经站（可选）"), viaInput);
        content->addLayout(form);

        QHBoxLayout* methods = new QHBoxLayout;
        stationsRadio = new QRadioButton(QStringLiteral("站点最少"), body);
        stationsRadio->setObjectName("fewestStationsRadio");
        transfersRadio = new QRadioButton(QStringLiteral("换乘最少"), body);
        transfersRadio->setObjectName("fewestTransfersRadio");
        QButtonGroup* group = new QButtonGroup(body);
        group->addButton(stationsRadio);
        group->addButton(transfersRadio);
        stationsRadio->setChecked(true);
        methods->addWidget(stationsRadio);
        methods->addWidget(transfersRadio);
        content->addLayout(methods);

        errorLabel = new QLabel(body);
        errorLabel->setObjectName("stationPanelError");
        errorLabel->setWordWrap(true);
        errorLabel->setStyleSheet("color:#b42318; font-size:12px;");
        errorLabel->hide();
        content->addWidget(errorLabel);
        QPushButton* confirm = new QPushButton(QStringLiteral("确定"), body);
        confirm->setObjectName("confirmRouteButton");
        content->addWidget(confirm);
        QPushButton* addStation = new QPushButton(QStringLiteral("新增自定义站点"), body);
        addStation->setObjectName("addStationButton");
        addStation->setStyleSheet("background:white; color:#3679b6; border:1px solid #cbd7e4;"
                                 "border-radius:5px; min-height:34px; font-size:14px;");
        addStation->setEnabled(static_cast<bool>(onAddStation));
        content->addWidget(addStation);
        resultsTitle = new QLabel(body);
        resultsTitle->setObjectName("routeOptionsTitle");
        resultsTitle->hide();
        content->addWidget(resultsTitle);
        resultsList = new QListWidget(body);
        resultsList->setObjectName("routeOptionsList");
        resultsList->setWordWrap(true);
        resultsList->setFixedHeight(240);
        resultsList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        resultsList->setStyleSheet(
            "QListWidget {background:white; color:#24384d; border:1px solid #cbd7e4;"
            "border-radius:5px; font-size:13px;}"
            "QListWidget::item {padding:8px; border-bottom:1px solid #e8eef4;}"
            "QListWidget::item:selected {background:#e7f1fc; color:#174d7e;}"
            "QScrollBar:vertical {background:#f2f2f2;}"
            "QScrollBar::handle:vertical {background:#9e9e9e;}"
            "QScrollBar::handle:vertical:hover {background:#808080;}");
        resultsList->hide();
        content->addWidget(resultsList);
        QPushButton* addLine = new QPushButton(QStringLiteral("新增自定义线路"), body);
        addLine->setObjectName("addLineButton");
        addLine->setStyleSheet(addStation->styleSheet());
        addLine->setEnabled(static_cast<bool>(onAddLine));
        content->addWidget(addLine);
        bodyScroll->setWidget(body);
        layout->addWidget(bodyScroll);
        bodyScroll->hide();

        connect(menuButton, &QToolButton::clicked, this, [this]() { toggle_panel(); });
        connect(confirm, &QPushButton::clicked, this, [this]() { submit_query(); });
        connect(addStation, &QPushButton::clicked, this, [this]() {
            if (onAddStation) onAddStation();
        });
        connect(addLine, &QPushButton::clicked, this, [this]() {
            if (onAddLine) onAddLine();
        });
        for (QLineEdit* input : {startInput, endInput, viaInput}) {
            connect(input, &QLineEdit::textChanged, this, [this]() { clear_routes(); });
        }
        for (QRadioButton* radio : {stationsRadio, transfersRadio}) {
            connect(radio, &QRadioButton::toggled, this, [this](bool checked) {
                if (checked) clear_routes();
            });
        }
        connect(resultsList, &QListWidget::itemClicked, this,
                [this](QListWidgetItem* item) { select_route(item->data(Qt::UserRole).toInt()); });
        connect(resultsList, &QListWidget::itemActivated, this,
                [this](QListWidgetItem* item) { select_route(item->data(Qt::UserRole).toInt()); });
    }

    QLineEdit* create_station_input(const QString& objectName, const QString& placeholder) {
        QLineEdit* input = new QLineEdit(body);
        input->setObjectName(objectName);
        input->setPlaceholderText(placeholder);
        input->setClearButtonEnabled(true);
        QCompleter* completer = new QCompleter(stationNames, input);
        completer->setObjectName(objectName + "Completer");
        completer->setCaseSensitivity(Qt::CaseInsensitive);
        completer->setFilterMode(Qt::MatchContains);
        completer->setCompletionMode(QCompleter::PopupCompletion);
        completer->setMaxVisibleItems(8);
        completer->popup()->setObjectName(objectName + "Suggestions");
        completer->popup()->setStyleSheet(
            "QAbstractItemView {background:white; color:#24384d; border:1px solid #cbd7e4;"
            "selection-background-color:#e7f1fc; selection-color:#24384d; font-size:14px;}"
            "QAbstractItemView::item {min-height:32px; padding:3px 8px;}");
        input->setCompleter(completer);
        QFont suggestionFont = input->font();
        suggestionFont.setPixelSize(14);
        completer->popup()->setFont(suggestionFont);
        completer->popup()->setItemDelegate(new StationSuggestionDelegate(completer->popup()));
        return input;
    }

    void toggle_panel() {
        const bool expanded = menuButton->isChecked();
        bodyScroll->setVisible(expanded);
        menuButton->setToolTip(expanded ? QStringLiteral("收回路线查询面板")
                                        : QStringLiteral("展开路线查询面板"));
        update_panel_size();
        raise();
    }

    void update_panel_size() {
        if (!bodyScroll) return;
        body->layout()->activate();
        const int available = parentWidget() ? parentWidget()->height() - y() - 80 : 700;
        bodyScroll->setFixedHeight(qMin(body->sizeHint().height(), qMax(120, available)));
        layout()->activate();
        adjustSize();
    }

    void clear_routes() {
        routeOptions.clear();
        resultsList->clear();
        resultsTitle->hide();
        resultsList->hide();
        errorLabel->hide();
        update_panel_size();
    }

    void show_routes() {
        resultsList->clear();
        for (std::size_t i = 0; i < routeOptions.size(); ++i) {
            const RouteResult& route = routeOptions[i];
            QStringList lines, transfers;
            for (std::size_t j = 0; j < route.lineIds.size(); ++j) {
                if (j == 0 || route.lineIds[j] != route.lineIds[j - 1]) {
                    lines.push_back(QString::fromUtf8(network.lines[route.lineIds[j]].name.c_str()));
                    if (j > 0) transfers.push_back(QString::fromUtf8(
                        network.stations[route.stationIds[j]].name.c_str()));
                }
            }
            QString text = QStringLiteral("方案 %1  ·  %2 站  ·  换乘 %3 次\n%4")
                .arg(static_cast<int>(i + 1)).arg(route.stopCount).arg(route.transferCount)
                .arg(lines.isEmpty() ? QStringLiteral("起终点相同，无需乘车") : lines.join(" → "));
            if (!transfers.isEmpty()) text += QStringLiteral("\n换乘站：") + transfers.join("、");
            QListWidgetItem* item = new QListWidgetItem(text, resultsList);
            item->setData(Qt::UserRole, static_cast<int>(i));
            item->setToolTip(text);
            const int width = bodyScroll->width() - 100;
            const QRect textBounds = resultsList->fontMetrics().boundingRect(
                QRect(0, 0, width, 10000), Qt::TextWordWrap, text);
            item->setSizeHint(QSize(width, qMax(76, textBounds.height() + 22)));
        }
        resultsList->setCurrentRow(-1);
        resultsTitle->setText(QStringLiteral("找到 %1 个方案，点击查看路线")
            .arg(static_cast<int>(routeOptions.size())));
        resultsTitle->setWordWrap(true);
        resultsTitle->show();
        resultsList->show();
    }

    void select_route(int index) {
        if (index < 0 || static_cast<std::size_t>(index) >= routeOptions.size()) return;
        if (onSelect) onSelect(lastQuery, lastMethod, routeOptions[index]);
    }

    bool read_query(RouteQuery& query, RouteSortMethod& method, std::string& error) const {
        const QString names[] = {startInput->text().trimmed(), endInput->text().trimmed(),
                                 viaInput->text().trimmed()};
        const QString labels[] = {QStringLiteral("起始站"), QStringLiteral("终点站"),
                                  QStringLiteral("途经站")};
        int ids[] = {-1, -1, -1};
        for (int i = 0; i < 3; ++i) {
            if (names[i].isEmpty()) {
                if (i == 2) {
                    continue;
                }
                error = (QStringLiteral("请输入%1。").arg(labels[i])).toUtf8().toStdString();
                return false;
            }
            const auto found = network.stationIdByName.find(names[i].toUtf8().toStdString());
            if (found == network.stationIdByName.end()) {
                error = QStringLiteral("%1不存在，请从下拉列表中选择完整站名。")
                            .arg(labels[i]).toUtf8().toStdString();
                return false;
            }
            ids[i] = found->second;
        }
        query.startId = ids[0];
        query.endId = ids[1];
        query.viaId = ids[2];
        method = transfersRadio->isChecked() ? RouteSortMethod::FewestTransfers
                                             : RouteSortMethod::FewestStations;
        error.clear();
        return true;
    }

    void submit_query() {
        RouteQuery query;
        RouteSortMethod method = RouteSortMethod::FewestStations;
        std::string error;
        std::vector<RouteResult> candidates;
        bool success = read_query(query, method, error);
        if (success) {
            if (onConfirm) {
                success = onConfirm(query, method, candidates, error);
                if (success && candidates.empty()) {
                    success = false;
                    error = "未找到可用路线。";
                }
            } else {
                success = false;
                error = "路线查询尚未接入。";
            }
        }
        if (success) {
            routeOptions = std::move(candidates);
            lastQuery = query;
            lastMethod = method;
            show_routes();
            errorLabel->clear();
            errorLabel->hide();
        } else {
            errorLabel->setText(error.empty() ? QStringLiteral("未找到可用路线。")
                                             : QString::fromUtf8(error.c_str()));
            errorLabel->show();
        }
        update_panel_size();
    }
};

}  // namespace

QWidget* create_station_panel(const MetroNetwork& network, QWidget* parent,
                              const RouteQueryHandler& onConfirm,
                              const RouteSelectionHandler& onSelect,
                              const std::function<void()>& onAddStation,
                              const std::function<void()>& onAddLine) {
    return new StationPanel(network, parent, onConfirm, onSelect, onAddStation, onAddLine);
}

void refresh_station_panel(QWidget* panel) {
    if (auto stationPanel = dynamic_cast<StationPanel*>(panel)) stationPanel->refresh_network();
}
