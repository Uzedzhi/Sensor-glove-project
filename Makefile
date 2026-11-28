.PHONY: all desktop firmware flash monitor check-idf

CMAKE ?= cmake
IDF_PY ?= idf.py
JOBS ?= 4
PORT ?= /dev/ttyACM0
BIN_DIR := bin

all: desktop firmware

$(BIN_DIR):
	mkdir -p "$@"

desktop: | $(BIN_DIR)
	$(CMAKE) -S desktop -B desktop/build $(DESKTOP_CMAKE_ARGS)
	$(CMAKE) --build desktop/build --target glove-workbench --parallel $(JOBS)
	cp desktop/build/glove-workbench "$(BIN_DIR)/"

check-idf:
	@test -n "$$IDF_PATH" || { echo "Загрузите окружение ESP-IDF: source ~/esp/esp-idf/export.sh" >&2; exit 1; }

firmware: check-idf | $(BIN_DIR)
	$(CMAKE) -S firmware -B firmware/build -G Ninja -DIDF_TARGET=esp32c3 $(FIRMWARE_CMAKE_ARGS)
	$(CMAKE) --build firmware/build --parallel $(JOBS)
	cp firmware/build/glove_bno055_console.bin firmware/build/bootloader/bootloader.bin firmware/build/partition_table/partition-table.bin "$(BIN_DIR)/"

flash: firmware
	$(IDF_PY) -C firmware -p "$(PORT)" flash

monitor: check-idf
	$(IDF_PY) -C firmware -p "$(PORT)" monitor

