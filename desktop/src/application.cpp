#include "application.hpp"
#include "wireless_link.hpp"

#include <utility>

#include <QAction>
#include <QJsonDocument>
#include <QJsonArray>
#include <QInputDialog>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QDialog>
#include <QDialogButtonBox>
#include <QRegularExpressionValidator>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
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

Application::Application(QString profile, bool dryRun, Config::Mode mode)
    : mode_(mode), profile_(std::move(profile)), glove_(dryRun, this) {
    QString error;
    const auto settings = LoadSettings(profile_, error);

    if (error.isEmpty()) {
        auto loaded = LoadOrCreateBindings(profile_, settings, error);
        if (loaded) bindings_ = *loaded;
    }

    setWindowTitle("Перчатка бесконечности");
    resize(1000, 760);

    auto* quit = new QAction("Выход", this);
    quit->setObjectName("quit");
    connect(quit, &QAction::triggered, this, [this] {
        DisconnectGlove();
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
    ShowBindings();
    BuildMouse(layout, settings);
    auto* reload = new QPushButton("Обновить");
    reload->setObjectName("reload");
    layout->addWidget(reload);
    connect(reload, &QPushButton::clicked, this, &Application::ReloadBindings);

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
    connect(close, &QPushButton::clicked, this, &Application::DisconnectGlove);
    connect(apply, &QPushButton::clicked, this, &Application::Apply);

    if (mode_ != Config::Mode::Usb) {
        wireless_ = new WirelessLink(mode_, this);
        connect(wireless_, &WirelessLink::PairingCodeRequested, this, &Application::AskForPairingCode);
        connect(wireless_, &WirelessLink::ManualWifiRequested, this, &Application::ShowWifiConnection);
        connect(wireless_, &WirelessLink::Streaming, &glove_, &Glove::SetWirelessConnected);
        connect(wireless_, &WirelessLink::Frame, this, [this](const auto& frame) {
            glove_.ReceiveWireless(frame, glove_.Now());
        });
        connect(wireless_, &WirelessLink::Status, this, [this](const auto& message) {
            statusBar()->showMessage(message);
        });
    }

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
    if (wireless_)
        wireless_->Start();
    else
        glove_.ConnectPort(Config::SerialPort);
    UpdateTelemetry();
}

void Application::DisconnectGlove() {
    if (wireless_)
        wireless_->Stop();
    glove_.Disconnect();
    statusBar()->clearMessage();
}

void Application::AskForPairingCode() {
    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("Сопряжение перчатки");
    auto* form = new QFormLayout(dialog);

    auto* code = new QLineEdit;
    code->setEchoMode(QLineEdit::Password);
    code->setMaxLength(6);
    code->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{6}"), code));
    form->addRow("Шестизначный код ESP", code);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    auto* accept = buttons->button(QDialogButtonBox::Ok);
    accept->setEnabled(false);
    connect(code, &QLineEdit::textChanged, dialog, [code, accept] {
        accept->setEnabled(code->hasAcceptableInput());
    });
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(wireless_, &WirelessLink::PairingCodeCanceled, dialog, &QDialog::reject);
    connect(dialog, &QDialog::finished, this, [this, code](int result) {
        wireless_->SubmitPairingCode(result == QDialog::Accepted ? code->text().toInt() : -1);
        code->clear();
    });
    dialog->open();
}

void Application::ShowWifiConnection(const QString& ssid, const QString& password) {
    auto* dialog = new QMessageBox(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("Wi-Fi перчатки");
    dialog->setTextFormat(Qt::PlainText);
    dialog->setText(QString("Подключись к сети %1 в настройках Linux.\nПароль: %2").arg(ssid, password));
    dialog->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    auto* connected = dialog->addButton("Я подключился", QMessageBox::AcceptRole);
    dialog->addButton(QMessageBox::Cancel);
    connect(wireless_, &WirelessLink::ManualWifiCanceled, dialog, &QMessageBox::reject);
    connect(dialog, &QMessageBox::finished, this, [this, dialog, connected] {
        wireless_->SubmitWifiConnection(dialog->clickedButton() == connected);
    });
    dialog->open();
}

// Действие, калибровка и текущее показание находятся в строке пальца.
void Application::BuildFingers(QVBoxLayout* layout, const Settings& settings) {
    fingers_ =
        Table("fingers",
              {"Палец", "Жест(сгиб)", "Сгиб", "Прямой", "Согнутый", "Изменить", "Жест(разг)", "Разогнутый"},
              4);
    fingers_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);

    for (int i = 0; i < 4; ++i) {
        fingers_->setItem(i, 0, new QTableWidgetItem(FingerLabels[i]));
        fingers_->setItem(i, 2, new QTableWidgetItem("—"));
        for (int dir = 0; dir < 2; ++dir) {
            actions_[i][dir] = new QComboBox;
            auto* box = actions_[i][dir];
            fingers_->setCellWidget(i, dir ? 6 : 1, box);
            connect(box, &QComboBox::activated, this, [this, box](int item) {
                if (box->itemData(item).isValid()) {
                    box->setProperty("previous", item);
                    return;
                }
                const int previous = box->property("previous").toInt();
                box->setCurrentIndex(previous);
                auto action = box->currentData().toJsonObject();
                if (action.isEmpty())
                    action = {{"type", "command"}, {"program", "mpv"}, {"args", QJsonArray{}}};
                bool ok;
                auto data = QInputDialog::getMultiLineText(this,
                                                           "Действие жеста",
                                                           "Действие в JSON",
                                                           QString::fromUtf8(QJsonDocument(action).toJson()),
                                                           &ok);
                if (!ok)
                    return;
                action = QJsonDocument::fromJson(data.toUtf8()).object();
                if (!ValidAction(action)) {
                    statusBar()->showMessage("Проверьте тип действия и параметры JSON.");
                    return;
                }
                int selected = box->findData(action);
                if (selected < 0) {
                    selected = box->count() - 1;
                    box->insertItem(selected, action["program"].toString("Своё действие"), action);
                }
                box->setCurrentIndex(selected);
                box->setProperty("previous", selected);
            });
        }
        const auto& finger = settings.fingers[i];
        const int values[] = {finger.straight, finger.bent, finger.extended};
        const int columns[] = {3, 4, 7};
        for (int point = 0; point < 3; ++point) {
            points_[i][point] = CalibrationPoint(values[point]);
            fingers_->setCellWidget(i, columns[point], points_[i][point]);
        }

        auto* buttons = new QWidget;
        auto* row = new QHBoxLayout(buttons);
        row->setContentsMargins(0, 0, 0, 0);

        for (int point = 0; point < 3; ++point) {
            auto* button = new QPushButton(QStringList{"П", "С", "Р"}[point]);
            row->addWidget(button);
            connect(button, &QPushButton::clicked, this, [this, i, point] {
                const auto& live = glove_.State();
                if (glove_.HasFreshFlex() && live.raw[i] >= 0) {
                    points_[i][point]->setValue(live.raw[i]);
                }
            });
        }
        fingers_->setCellWidget(i, 5, buttons);
    }

    layout->addWidget(fingers_);
}

void Application::ShowBindings() {
    const QStringList labels{"Нет", "ЛКМ", "ПКМ", "СКМ", "Двойной ЛКМ", "Пауза движения"};
    for (int i = 0; i < 4; ++i) {
        for (int dir = 0; dir < 2; ++dir) {
            auto* box = actions_[i][dir];
            box->clear();
            for (int j = 0; j < labels.size(); ++j)
                box->addItem(labels[j], MouseAction(j));
            auto triple = MouseAction(DoubleClick);
            triple["count"] = 3;
            box->addItem("Тройной ЛКМ", triple);
            box->addItem("Прокрутка", QJsonObject{{"type", "hold_scroll"}});
            int index = FindBinding(bindings_, SinglePattern(i, dir ? Extend : Bend));
            if (index >= 0) {
                const auto& b = bindings_[index];
                int item = box->findData(b.action);
                if (item < 0) {
                    item = box->count();
                    box->addItem(b.name, b.action);
                }
                box->setCurrentIndex(item);
                box->setToolTip(QString::fromUtf8(QJsonDocument(b.action).toJson(QJsonDocument::Compact)));
            } else
                box->setToolTip({});
            box->setProperty("previous", box->currentIndex());
            box->addItem("Своё действие…");
        }
    }
}

void Application::ReloadBindings() {
    QString error;
    auto loaded = ReadBindings(BindingsPath(profile_), error);
    if (!loaded) {
        statusBar()->showMessage(error);
        return;
    }
    bindings_ = *loaded;
    ShowBindings();
    auto settings = glove_.GetSettings();
    settings.bindings = bindings_;
    glove_.Apply(settings);
    statusBar()->showMessage("Жесты обновлены.");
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
        finger.extended = points_[i][2]->value();
    }

    settings.bindings = bindings_;
    return settings;
}

void Application::Apply() {
    auto settings = ReadSettings();
    QString error;
    const auto path = BindingsPath(profile_);
    auto merged = ReadBindings(path, error);
    if (!merged) {
        statusBar()->showMessage(error);
        return;
    }
    const auto disk = *merged;
    for (int i = 0; i < 4; ++i) {
        const auto& f = settings.fingers[i];
        if (f.extended >= 0 && f.straight >= 0 &&
            (f.extended == f.straight ||
             (f.bent >= 0 && (f.bent - f.straight) * (f.extended - f.straight) >= 0))) {
            statusBar()->showMessage(FingerLabels[i] + ": проверьте три точки калибровки");
            return;
        }
        for (int dir = 0; dir < 2; ++dir) {
            const auto pattern = SinglePattern(i, dir ? Extend : Bend);
            const int old = FindBinding(bindings_, pattern);
            const int current = FindBinding(*merged, pattern);
            const auto selected = actions_[i][dir]->currentData().toJsonObject();
            if (selected == (old >= 0 ? bindings_[old].action : QJsonObject{}))
                continue;
            if ((old < 0) != (current < 0) || (old >= 0 && !(bindings_[old] == merged->at(current)))) {
                statusBar()->showMessage("Назначение изменено в файле. Нажмите «Обновить».");
                return;
            }
            if (selected.isEmpty())
                merged->removeAt(current);
            else if (current >= 0)
                (*merged)[current].action = selected;
            else
                merged->append({FingerLabels[i] + (dir ? " (разгиб)" : " (сгиб)"), pattern, selected});
        }
    }
    if (!SaveSettings(profile_, settings, error)) {
        statusBar()->showMessage(error);
        return;
    }
    if (*merged != disk && !WriteBindings(path, *merged, error)) {
        glove_.Apply(settings);
        statusBar()->showMessage("Калибровка сохранена. " + error);
        return;
    }
    bindings_ = *merged;
    settings.bindings = bindings_;
    ShowBindings();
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
        else if (live.enabled && live.scrolling)
            readings << "Вертикальная прокрутка";

        const auto& angles = live.angles;
        const auto& calibration = live.calibration;

        readings << QString("Yaw/Pitch/Roll: %1 / %2 / %3 °")
                        .arg(angles.x(), 0, 'f', 1)
                        .arg(angles.y(), 0, 'f', 1)
                        .arg(angles.z(), 0, 'f', 1);

        readings << QString("Cal SYS/GYR/ACC/MAG: %1 / %2 / %3 / %4")
                        .arg(calibration[0])
                        .arg(calibration[1])
                        .arg(calibration[2])
                        .arg(calibration[3]);

        telemetry_->setText(readings.join('\n'));
    }

    const bool freshFlex = glove_.HasFreshFlex();
    for (int i = 0; i < 4; ++i) {
        const auto& finger = glove_.GetSettings().fingers[i];
        const int raw = freshFlex ? live.raw[i] : -1;
        const auto bend = BendPercent(raw, finger);
        fingers_->item(i, 2)->setText(bend ? QString::number(*bend, 'f', 1) : "—");
    }
}
