#include "mouse.hpp"

#include <cerrno>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <linux/uinput.h>
#include <unistd.h>

Mouse::~Mouse() {
    Close();
}

void Mouse::Close() {
    if (fd_ >= 0) {
        ioctl(fd_, UI_DEV_DESTROY);
        close(fd_);
    }

    fd_ = -1;
    Reset();
}

bool Mouse::Open() {
    if (Available())
        return true;

    fd_ = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd_ < 0) {
        error_ = "Открытие uinput: " + QString::fromLocal8Bit(std::strerror(errno));
        return false;
    }

    // Виртуальная мышь передаёт движение, колесо и три кнопки.
    bool ok = true;
    for (int type : {EV_KEY, EV_REL})
        ok &= ioctl(fd_, UI_SET_EVBIT, type) == 0;
    for (int key : {BTN_LEFT, BTN_RIGHT, BTN_MIDDLE})
        ok &= ioctl(fd_, UI_SET_KEYBIT, key) == 0;
    for (int axis : {REL_X, REL_Y, REL_WHEEL})
        ok &= ioctl(fd_, UI_SET_RELBIT, axis) == 0;

    uinput_setup setup{};
    setup.id.bustype = BUS_VIRTUAL;
    std::strcpy(setup.name, "Glove Workbench");

    if (ok)
        ok = ioctl(fd_, UI_DEV_SETUP, &setup) == 0 && ioctl(fd_, UI_DEV_CREATE) == 0;

    if (!ok) {
        error_ = "uinput: " + QString::fromLocal8Bit(std::strerror(errno));
        Close();
    } else {
        error_.clear();
    }

    return ok;
}

// Каждое событие содержит тип, код и значение. SYN_REPORT ниже отмечает
// границу отчёта, после которой система применяет отправленные изменения.
void Mouse::Emit(unsigned short type, unsigned short code, int value) {
    if (dryRun_ || fd_ < 0)
        return;

    input_event event{};
    event.type = type;
    event.code = code;
    event.value = value;

    if (write(fd_, &event, sizeof(event)) != static_cast<ssize_t>(sizeof(event))) {
        error_ = "Ошибка записи uinput";
        Close();
    }
}

QPoint Mouse::Move(QPointF delta) {
    remainder_ += delta;
    const QPoint step(std::trunc(remainder_.x()), std::trunc(remainder_.y()));
    remainder_ -= step;

    if (!step.isNull()) {
        Emit(EV_REL, REL_X, step.x());
        Emit(EV_REL, REL_Y, step.y());
        Emit(EV_SYN, SYN_REPORT, 0);
    }

    return step;
}

int Mouse::Scroll(double cursorY) {
    // Вверх у курсора — отрицательный Y, у колеса — положительный шаг.
    wheelRemainder_ -= cursorY / Config::CursorUnitsPerWheelStep;
    const int steps = static_cast<int>(wheelRemainder_);
    wheelRemainder_ -= steps;
    if (steps) {
        Emit(EV_REL, REL_WHEEL, steps);
        Emit(EV_SYN, SYN_REPORT, 0);
    }
    return steps;
}

void Mouse::SetButton(Action action, bool pressed) {
    const int code = action == RightClick ? BTN_RIGHT : action == MiddleClick ? BTN_MIDDLE : BTN_LEFT;
    Emit(EV_KEY, code, pressed);
    Emit(EV_SYN, SYN_REPORT, 0);
}

void Mouse::Click(Action action) {
    SetButton(action, true);
    SetButton(action, false);
}
