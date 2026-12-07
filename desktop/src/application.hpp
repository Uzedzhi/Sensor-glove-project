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

// Все настройки находятся в основном окне без вкладок.
// Порт и скрытые параметры задаются в config.hpp, профиль хранит поля формы.
class Application : public QMainWindow {
public:
    Application(QString profile, bool dryRun);
    void ConnectGlove();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void BuildFingers(QVBoxLayout* layout, const Settings& settings);
    void BuildMouse(QVBoxLayout* layout, const Settings& settings);
    Settings ReadSettings() const;
    void Apply();
    void UpdateTelemetry();

    QString profile_;
    Glove glove_;

    // Калибровки и действие на сгиб каждого пальца.
    QTableWidget* fingers_;
    std::array<std::array<QSpinBox*, 2>, 4> points_;
    std::array<QComboBox*, 4> actions_;

    // Плоскость, знак и чувствительность каждой координаты курсора.
    std::array<QComboBox*, 2> planes_;
    std::array<QCheckBox*, 2> invert_;
    std::array<QDoubleSpinBox*, 2> gain_;
    QPushButton* enable_;

    QLabel* telemetry_;
    QLabel* preview_;
    QLabel* error_;
};
