# Сенсорная перчатка

[Qt Workbench](desktop/README.md) — одно C++17 / Qt 6 приложение для просмотра
данных, управления курсором и настройки жестов. [Прошивка](firmware/README.md) —
ESP-IDF на XIAO ESP32-C3, BNO055 и четыре Flex на D0–D3. Передача — USB.

```bash
cmake -S desktop -B desktop/build
cmake --build desktop/build -j4
./desktop/build/glove-workbench --dry-run
```

Подробности переработки и проверки: [QT_REWRITE.md](desktop/QT_REWRITE.md).

Общее описание проекта: [PP (1).pdf](PP%20(1).pdf).
