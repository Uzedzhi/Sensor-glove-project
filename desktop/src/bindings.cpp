#include "bindings.hpp"
#include "settings.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

QString SinglePattern(int channel, QChar direction) {
    QString pattern(4, AnyFinger);
    pattern[PatternPosition[channel]] = direction;
    return pattern;
}

QString BindingsPath(const QString& profile) {
    return QFileInfo(profile).dir().filePath("gestures.json");
}

int FindBinding(const Bindings& bindings, const QString& pattern) {
    for (int i = 0; i < bindings.size(); ++i)
        if (bindings[i].pattern == pattern)
            return i;
    return -1;
}

QJsonObject MouseAction(int legacy) {
    switch (legacy) {
    case LeftClick:
        return {{"type", "hold_button"}, {"button", "left"}};
    case RightClick:
        return {{"type", "hold_button"}, {"button", "right"}};
    case MiddleClick:
        return {{"type", "click"}, {"button", "middle"}, {"count", 1}};
    case DoubleClick:
        return {{"type", "click"}, {"button", "left"}, {"count", 2}};
    case HoldMotion:
        return {{"type", "hold_motion"}};
    default:
        return {};
    }
}

bool ValidAction(const QJsonObject& action) {
    const auto type = action["type"].toString();
    const auto button = action["button"].toString();
    if (type == "hold_motion" || type == "hold_scroll")
        return true;
    if (type == "hold_button")
        return button == "left" || button == "right";
    if (type == "click")
        return (button == "left" || button == "middle" || button == "right") && action["count"].toInt() > 0;
    if (type != "command" || action["program"].toString().trimmed().isEmpty() || !action["args"].isArray())
        return false;
    for (const auto& arg : action["args"].toArray())
        if (!arg.isString())
            return false;
    return true;
}

std::optional<Bindings> ReadBindings(const QString& path, QString& error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = path + ": " + file.errorString();
        return {};
    }
    QJsonParseError parse;
    const auto root = QJsonDocument::fromJson(file.readAll(), &parse).object();
    if (parse.error != QJsonParseError::NoError || root["version"].toInt() != 1 ||
        !root["gestures"].isArray()) {
        error = parse.error == QJsonParseError::NoError
                    ? "Нужны version = 1 и массив gestures"
                    : QString("Ошибка JSON, байт %1: %2").arg(parse.offset).arg(parse.errorString());
        return {};
    }
    Bindings result;
    for (const auto& entry : root["gestures"].toArray()) {
        const auto obj = entry.toObject();
        Binding b{obj["name"].toString(),
                  obj["pattern"].toString().replace(QChar(u'Х'), AnyFinger),
                  obj["action"].toObject()};
        bool valid = b.pattern.size() == 4 && b.pattern.count(AnyFinger) < 4;
        for (auto c : b.pattern)
            valid &= c == Bend || c == Extend || c == AnyFinger;
        if (!valid || b.name.trimmed().isEmpty() || !ValidAction(b.action) ||
            FindBinding(result, b.pattern) >= 0) {
            error = QString("Жест №%1 (%2): проверьте имя, уникальность шаблона и параметры действия")
                        .arg(result.size() + 1)
                        .arg(b.name);
            return {};
        }
        result.push_back(b);
    }
    error.clear();
    return result;
}

bool WriteBindings(const QString& path, const Bindings& bindings, QString& error) {
    QJsonArray entries;
    for (const auto& b : bindings)
        entries.append(QJsonObject{{"name", b.name}, {"pattern", b.pattern}, {"action", b.action}});
    const auto data = QJsonDocument(QJsonObject{{"version", 1}, {"gestures", entries}}).toJson();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        error = path + ": " + file.errorString();
        return false;
    }
    error.clear();
    return true;
}
