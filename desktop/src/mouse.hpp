#pragma once

#include <QPointF>
#include <QString>

#include "settings.hpp"

// Маленькая Linux-часть приложения: относительные события через /dev/uinput.
// В dry-run считаются те же шаги, но системное устройство не открывается.
class Mouse {
public:
    explicit Mouse(bool dryRun) : dryRun_(dryRun) {}

    ~Mouse();

    bool Open();
    void Close();

    bool Available() const { return dryRun_ || fd_ >= 0; }

    QString Error() const { return error_; }

    QPoint Move(QPointF delta);
    int Scroll(double cursorY);
    void SetButton(Action action, bool pressed);
    void Click(Action action);

    void Reset() {
        remainder_ = {};
        wheelRemainder_ = 0;
    }

private:
    void Emit(unsigned short type, unsigned short code, int value);

    bool dryRun_;
    int fd_ = -1;
    QString error_;

    // uinput принимает целые шаги. Дробь переносим в следующее движение,
    // иначе маленькие медленные повороты постоянно округлялись бы до нуля.
    QPointF remainder_;
    double wheelRemainder_ = 0;
};
