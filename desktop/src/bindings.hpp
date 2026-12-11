#pragma once
#include <QJsonObject>
#include <QStringList>
#include <QVector>
#include <optional>

inline const QChar Bend(u'С'), Extend(u'Р'), AnyFinger(u'X');
inline constexpr int PatternPosition[] = {3, 1, 2, 0}; // ADC channel → thumb/index/middle/ring
QString SinglePattern(int channel, QChar direction);

struct Binding {
    QString name;
    QString pattern;
    QJsonObject action;

    bool operator==(const Binding& b) const {
        return name == b.name && pattern == b.pattern && action == b.action;
    }
};

using Bindings = QVector<Binding>;
QString BindingsPath(const QString& profile);
std::optional<Bindings> ReadBindings(const QString& path, QString& error);
bool WriteBindings(const QString& path, const Bindings& bindings, QString& error);
int FindBinding(const Bindings& bindings, const QString& pattern);
QJsonObject MouseAction(int legacy);
bool ValidAction(const QJsonObject& action);
