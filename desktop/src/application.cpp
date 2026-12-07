#include "application.hpp"

#include <algorithm>
#include <utility>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStatusBar>
#include <QStyle>
#include <QSystemTrayIcon>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {
QSpinBox* CalibrationPoint(int value) {
    auto* field = new QSpinBox;
    field->setRange(-1, 4095);
    field->setSpecialValueText("—");
    field->setValue(value);
    return field;
}

QDoubleSpinBox* Sensitivity(double value) {
    auto* field = new QDoubleSpinBox;
    field->setRange(.1, 200);
    field->setDecimals(2);
    field->setValue(value);
    return field;
}

QTableWidget* Table(const QString& name, const QStringList& headings, int rows) {
    auto* table = new QTableWidget(rows, headings.size());
    table->setObjectName(name);
    table->setHorizontalHeaderLabels(headings);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setMinimumHeight(150);
    return table;
}
} // namespace

Application::Application(QString profile, bool dryRun) : profile_(std::move(profile)), glove_(dryRun, this) {
    QString error;
    const auto settings = LoadSettings(profile_, error);

    setWindowTitle("Перчатка бесконечности");
    resize(1000, 760);

    auto* quit = new QAction("Выход", this);
    quit->setObjectName("quit");
    connect(quit, &QAction::triggered, this, [this] {
        glove_.Disconnect();
        QApplication::quit();
    });
    menuBar()->addAction(quit);

    auto* tray = new QSystemTrayIcon(style()->standardIcon(QStyle::SP_ComputerIcon), this);
    auto* trayMenu = new QMenu(this);
    trayMenu->addAction("Открыть", this, [this] {
        showNormal();
        raise();
        activateWindow();
    });
    trayMenu->addAction(quit);
    tray->setContextMenu(trayMenu);
    tray->setToolTip(windowTitle());
    tray->show();

    auto* content = new QWidget;
    auto* layout  = new QVBoxLayout(content);

    auto* connectionRow = new QHBoxLayout;
    auto* open  = new QPushButton("Подключить");
    auto* close = new QPushButton("Отключить");
    open->setObjectName("connect");
    close->setObjectName("disconnect");
    connectionRow->addWidget(open);
    connectionRow->addWidget(close);
    layout->addLayout(connectionRow);

    BuildFingers(layout, settings);
    BuildMouse(layout, settings);

    auto* apply = new QPushButton("Применить и сохранить");
    apply->setObjectName("apply");
    layout->addWidget(apply);

    // Прокрутка оставляет все элементы доступными на небольшом экране.
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setWidget(content);
    setCentralWidget(scroll);

    // Ошибки остаются видны, без общей строки USB/RX/возраста над формой.
    error_ = new QLabel;
    error_->setObjectName("error");
    statusBar()->addPermanentWidget(error_);

    connect(open,  &QPushButton::clicked, this, &Application::ConnectGlove);
    connect(close, &QPushButton::clicked, &glove_, &Glove::Disconnect);
    connect(apply, &QPushButton::clicked, this, &Application::Apply);

    auto* refresh = new QTimer(this);
    connect(refresh, &QTimer::timeout, this, &Application::UpdateTelemetry);
    refresh->start(50);

    // В Glove попадают значения, показанные Qt-полями, и defaults из config.hpp.
    glove_.Apply(ReadSettings());
    statusBar()->showMessage(error);
    UpdateTelemetry();
}

void Application::closeEvent(QCloseEvent* event) {
    // Сохраняем окно и Glove в том же цикле обработки данных.
    event->ignore();
    if (QSystemTrayIcon::isSystemTrayAvailable())
        hide();
    else
        showMinimized();
}

// Порт меняется только в config.hpp. Main вызывает этот же метод при запуске.
void Application::ConnectGlove() {
    glove_.ConnectPort(Config::SerialPort);
    UpdateTelemetry();
}

// Действие размещено прямо рядом с калибровкой того же пальца.
// Текущий raw остаётся внутри Glove для захвата точек и расчёта процента.
void Application::BuildFingers(QVBoxLayout* layout, const Settings& settings) {
    fingers_ = Table("fingers", {"Палец", "Жест", "Сгиб", "Прямой", "Согнутый", "Изменить"}, 4);

    for (int i = 0; i < 4; ++i) {
        fingers_->setItem(i, 0, new QTableWidgetItem(FingerLabels[i]));
        fingers_->setItem(i, 2, new QTableWidgetItem("—"));

        actions_[i] = new QComboBox;
        actions_[i]->addItems({"None", "ЛКМ", "ПКМ", "СКМ", "Двойной ЛКМ", "Пауза движения"});
        actions_[i]->setToolTip("ЛКМ и ПКМ удерживаются, пока палец согнут");
        actions_[i]->setCurrentIndex(settings.fingers[i].action);
        fingers_->setCellWidget(i, 1, actions_[i]);

        for (int point = 0; point < 2; ++point) {
            points_[i][point] =
                CalibrationPoint(point ? settings.fingers[i].bent : settings.fingers[i].straight);
            fingers_->setCellWidget(i, 3 + point, points_[i][point]);
        }

        // П — прямой палец, С — согнутый, × — очистить обе точки.
        auto* buttons = new QWidget;
        auto* row = new QHBoxLayout(buttons);
        row->setContentsMargins(0, 0, 0, 0);

        for (int point = 0; point < 3; ++point) {
            auto* button = new QPushButton(QStringList{"П", "С", "×"}[point]);
            row->addWidget(button);
            connect(button, &QPushButton::clicked, this, [this, i, point] {
                const auto& live = glove_.State();
                if (point == 2) {
                    points_[i][0]->setValue(-1);
                    points_[i][1]->setValue(-1);
                } else if (glove_.HasFreshFlex() && live.raw[i] >= 0) {
                    points_[i][point]->setValue(live.raw[i]);
                }
            });
        }
        fingers_->setCellWidget(i, 5, buttons);
    }

    layout->addWidget(fingers_);
}

void Application::BuildMouse(QVBoxLayout* layout, const Settings& settings) {
    auto* axes = Table("axes", {"Курсор", "Плоскость", "Инверсия", "Единиц / градус"}, 2);
    axes->setMinimumHeight(100);
    axes->setMaximumHeight(120);

    for (int i = 0; i < 2; ++i) {
        axes->setItem(i, 0, new QTableWidgetItem(i == 0 ? "X / вправо" : "Y / вниз"));
        planes_[i] = new QComboBox;
        planes_[i]->addItems(PlaneNames);
        planes_[i]->setCurrentIndex(settings.axes[i].plane);
        invert_[i] = new QCheckBox;
        invert_[i]->setChecked(settings.axes[i].invert);
        gain_[i] = Sensitivity(settings.axes[i].gain);
        axes->setCellWidget(i, 1, planes_[i]);
        axes->setCellWidget(i, 2, invert_[i]);
        axes->setCellWidget(i, 3, gain_[i]);
    }

    layout->addWidget(axes);

    auto* controls = new QHBoxLayout;
    enable_ = new QPushButton;
    auto* center = new QPushButton("Установить опору");
    enable_->setObjectName("enable");
    center->setObjectName("center");
    controls->addWidget(enable_);
    controls->addWidget(center);
    layout->addLayout(controls);

    connect(enable_, &QPushButton::clicked, this, [this] {
        if (!glove_.Enable(!glove_.State().enabled))
            statusBar()->showMessage("Нужны свежие данные, 1 с прогрева и доступ к мыши.");
    });
    connect(center, &QPushButton::clicked, &glove_, &Glove::Recenter);

    telemetry_ = new QLabel;
    telemetry_->setObjectName("telemetry");
    telemetry_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(telemetry_);

    preview_ = new QLabel;
    preview_->setMinimumHeight(120);
    layout->addWidget(preview_);
}

// Поля скрытых параметров здесь не читаются: Settings берёт их из config.hpp.
Settings Application::ReadSettings() const {
    Settings settings;

    for (int i = 0; i < 2; ++i) {
        auto& axis = settings.axes[i];
        axis.plane = Plane(planes_[i]->currentIndex());
        axis.invert = invert_[i]->isChecked();
        axis.gain = gain_[i]->value();
    }

    for (int i = 0; i < 4; ++i) {
        auto& finger = settings.fingers[i];
        finger.straight = points_[i][0]->value();
        finger.bent = points_[i][1]->value();
        finger.action = Action(actions_[i]->currentIndex());
    }

    return settings;
}

void Application::Apply() {
    const auto settings = ReadSettings();
    QString error;

    // Ошибка записи оставляет введённые поля и действующие настройки прежними.
    if (!SaveSettings(profile_, settings, error)) {
        statusBar()->showMessage(error);
        return;
    }

    glove_.Apply(settings);
    statusBar()->showMessage("Настройки сохранены и применены.");
}

void Application::UpdateTelemetry() {
    const auto& live = glove_.State();
    error_->setText(glove_.Error());
    enable_->setText(live.enabled ? "Пауза движения" : "Включить движение");

    if (live.orientationAt < 0) {
        telemetry_->setText("BNO055: нет данных");
    } else {
        QStringList readings;
        if (live.enabled && live.motionHeld)
            readings << "Движение приостановлено жестом";

        const auto& rotation = live.rotation;
        const auto& angles = live.angles;
        const auto& calibration = live.calibration;

        readings << QString("W/X/Y/Z: %1 / %2 / %3 / %4")
                        .arg(rotation.scalar(), 0, 'f', 4)
                        .arg(rotation.x(), 0, 'f', 4)
                        .arg(rotation.y(), 0, 'f', 4)
                        .arg(rotation.z(), 0, 'f', 4);

        readings << QString("Yaw/Pitch/Roll: %1 / %2 / %3 °")
                        .arg(angles.x(), 0, 'f', 1)
                        .arg(angles.y(), 0, 'f', 1)
                        .arg(angles.z(), 0, 'f', 1);

        readings << QString("Cal SYS/GYR/ACC/MAG: %1 / %2 / %3 / %4")
                        .arg(calibration[0])
                        .arg(calibration[1])
                        .arg(calibration[2])
                        .arg(calibration[3]);

        readings
            << QString("Смещение preview: %1 / %2 (масштаб 1:3)").arg(live.total.x()).arg(live.total.y());

        telemetry_->setText(readings.join('\n'));
    }

    // Preview — накопленное относительное движение с ограничением только рисунка.
    QPixmap image(440, 120);
    image.fill(palette().base().color());
    QPainter painter(&image);
    painter.setPen(palette().mid().color());
    painter.drawLine(0, 60, 440, 60);
    painter.drawLine(220, 0, 220, 120);

    const int x = 220 + std::clamp(live.total.x() / 3, -215, 215);
    const int y = 60 + std::clamp(live.total.y() / 3, -55, 55);
    painter.setPen(Qt::blue);
    painter.drawEllipse(QPoint(x, y), 4, 4);
    painter.end();
    preview_->setPixmap(image);

    // Текущий raw нужен для вычисления процента, но отдельной колонки больше нет.
    const bool freshFlex = glove_.HasFreshFlex();
    for (int i = 0; i < 4; ++i) {
        const auto& finger = glove_.GetSettings().fingers[i];
        const double bend = freshFlex ? BendPercent(live.raw[i], finger) : -1;
        fingers_->item(i, 2)->setText(bend < 0 ? "—" : QString::number(bend, 'f', 1));
    }
}
