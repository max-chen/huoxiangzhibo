#!/usr/bin/env bash
# Sourcing this file only modifies this shell. Does not alter global ESP-IDF installs.
export IDF_PATH="${IDF_PATH:-$HOME/esp/esp-idf}"
export IDF_PYTHON_ENV_PATH="${IDF_PYTHON_ENV_PATH:-$HOME/.espressif/python_env/idf6.1_py3.14_env}"
export PATH="$IDF_PYTHON_ENV_PATH/bin:$IDF_PATH/tools:$HOME/.espressif/tools/xtensa-esp-elf/esp-15.2.0_20251204/xtensa-esp-elf/bin:$PATH"
export IDF_TOOLS_PATH="${IDF_TOOLS_PATH:-$HOME/.espressif}"
export ESP_IDF_VERSION="6.1.0"
