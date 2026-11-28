# Сенсорная перчатка

в firmware - реализация драйвера для считывания данных с BNO
в desktop - графическая оболочка на Qt для управления курсором, натсройки жестов и просмотра данных.
Сборка обоих проектов из корня (нужны Qt 6, CMake, Ninja и установленный ESP-IDF):

```bash
source ~/esp/esp-idf/export.sh
make all # собрать desktop и firmware
make flash PORT=/dev/ttyACM0 # загрузка на ESP 
make monitor # просмотр данных с драйвера
./bin/glove-workbench
```