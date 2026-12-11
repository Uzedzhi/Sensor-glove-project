#pragma once

#include <QMainWindow>
#include "glove.hpp"

class QCheckBox;
class QCloseEvent;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QVBoxLayout;
class WirelessLink;

// Все настройки находятся в основном окне без вкладок.
// Порт и скрытые параметры задаются в config.hpp, профиль хранит поля формы.
class Application : public QMainWindow {
public:
    Application(QString profile, bool dryRun, Config::Mode mode = Config::Transport);
    void ConnectGlove();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void DisconnectGlove();
    void AskForPairingCode();
    void ShowWifiConnection(const QString& ssid, const QString& password);
    void BuildFingers(QVBoxLayout* layout, const Settings& settings);
    void BuildMouse(QVBoxLayout* layout, const Settings& settings);
    Settings ReadSettings() const;
    void Apply();
    void ReloadBindings();
    void ShowBindings();
    Bindings bindings_;
    void UpdateTelemetry();

    Config::Mode mode_;
    QString profile_;
    Glove glove_;
    WirelessLink* wireless_ = nullptr;

    // Калибровки и действие на сгиб каждого пальца.
    QTableWidget* fingers_;
    std::array<std::array<QSpinBox*, 3>, 4> points_;
    std::array<std::array<QComboBox*, 2>, 4> actions_;

    // Плоскость, знак и чувствительность каждой координаты курсора.
    std::array<QComboBox*, 2> planes_;
    std::array<QCheckBox*, 2> invert_;
    std::array<QDoubleSpinBox*, 2> gain_;
    QPushButton* enable_;

    QLabel* telemetry_;
    QLabel* error_;
};
