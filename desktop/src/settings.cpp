#include "settings.hpp"

#include <algorithm>
#include <cmath>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

// Слишком близкие точки усиливают шум ADC при переводе в проценты.
bool Calibrated(const Finger& finger) {
    return finger.straight >= 0 && finger.bent >= 0 && std::abs(finger.bent - finger.straight) >= 32;
}

// Формула работает и для делителя, у которого raw уменьшается при сгибании.
// Неизвестное измерение / отсутствие калибровки обозначаем -1, а не нулевым сгибом.
double BendPercent(int raw, const Finger& finger) {
    if (raw < 0 || !Calibrated(finger))
        return -1;

    const double fraction = double(raw - finger.straight) / (finger.bent - finger.straight);
    return 100 * std::clamp(fraction, 0.0, 1.0);
}

QString ProfilePath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
           "/glove-mouse/config.json";
}

Settings LoadSettings(const QString& path, QString& error) {
    Settings settings;
    QFile file(path);

    // При первом запуске файла ещё нет — используем значения структуры Settings.
    if (!file.exists())
        return settings;

    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return settings;
    }

    const auto document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) {
        error = "Не удалось прочитать JSON-объект настроек";
        return settings;
    }

    // Читаем наш формат, используя defaults для отсутствующих полей.
    // Допустимые диапазоны редактирования задаются Qt-полями окна.
    const auto json = document.object();

    for (int i = 0; i < 2; ++i) {
        auto& axis = settings.axes[i];
        const auto value = json[i == 0 ? "x" : "y"].toObject();
        const int plane = PlaneNames.indexOf(value["plane"].toString(PlaneNames[axis.plane]));

        axis.plane = plane < 0 ? Off : Plane(plane);
        axis.invert = value["invert"].toBool(axis.invert);
        axis.gain = value["gain"].toDouble(axis.gain);
    }

    const auto flex = json["flex"].toObject();
    const auto gestures = json["gestures"].toObject();

    for (int i = 0; i < 4; ++i) {
        auto& finger = settings.fingers[i];
        const auto points = flex[FingerNames[i]].toObject();
        const int action = ActionNames.indexOf(gestures[FingerNames[i] + "_bend"].toString());

        finger.straight = points["straight_raw"].toInt(-1);
        finger.bent = points["bent_raw"].toInt(-1);
        finger.action = action < 0 ? None : Action(action);
    }

    // Скрытые параметры берутся из config.hpp. Старые поля профиля игнорируются.
    return settings;
}

bool SaveSettings(const QString& path, const Settings& settings, QString& error) {
    QJsonObject json;
    json["version"] = 1;

    for (int i = 0; i < 2; ++i) {
        const auto& axis = settings.axes[i];
        QJsonObject value;
        value["plane"] = PlaneNames[axis.plane];
        value["invert"] = axis.invert;
        value["gain"] = axis.gain;
        json[i == 0 ? "x" : "y"] = value;
    }

    QJsonObject flex;
    QJsonObject gestures;

    for (int i = 0; i < 4; ++i) {
        const auto& finger = settings.fingers[i];

        // Сохраняем и незавершённую калибровку. Пригодность проверяет
        // BendPercent перед использованием, поэтому остальные настройки
        // можно применять независимо от готовности конкретного пальца.
        QJsonObject points;
        points["straight_raw"] = finger.straight < 0 ? QJsonValue() : QJsonValue(finger.straight);
        points["bent_raw"] = finger.bent < 0 ? QJsonValue() : QJsonValue(finger.bent);
        flex[FingerNames[i]] = points;
        gestures[FingerNames[i] + "_bend"] = ActionNames[finger.action];
    }

    json["flex"] = flex;
    json["gestures"] = gestures;

    // QSaveFile заменяет старый файл только после успешного commit.
    // При ошибке записи окно оставляет действующие настройки прежними.
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    const auto bytes = QJsonDocument(json).toJson();

    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        error = file.errorString();
        return false;
    }

    error.clear();
    return true;
}
