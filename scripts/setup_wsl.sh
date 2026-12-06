#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

echo "[1/4] Installing build dependencies in Ubuntu WSL..."
export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install -y clang-18 lld-18 make wget unzip ca-certificates

if [ ! -d /opt/ps5-payload-sdk ]; then
    echo "[2/4] Downloading latest ps5-payload-sdk..."
    TMP_SDK="$(mktemp -d)"
    wget -q -O "${TMP_SDK}/ps5-payload-sdk.zip" \
        https://github.com/ps5-payload-dev/sdk/releases/latest/download/ps5-payload-sdk.zip
    unzip -q "${TMP_SDK}/ps5-payload-sdk.zip" -d /opt
    rm -rf "${TMP_SDK}"
else
    echo "[2/4] /opt/ps5-payload-sdk already installed."
fi

if [ ! -f "${PROJECT_DIR}/third_party/sqlite3.c" ] || [ ! -f "${PROJECT_DIR}/third_party/sqlite3.h" ]; then
    echo "[3/4] Downloading SQLite amalgamation (3.46.1)..."
    mkdir -p "${PROJECT_DIR}/third_party"
    TMP_SQL="$(mktemp -d)"
    wget -q -O "${TMP_SQL}/sqlite.zip" \
        https://www.sqlite.org/2024/sqlite-amalgamation-3460100.zip
    unzip -q -j "${TMP_SQL}/sqlite.zip" "*/sqlite3.c" "*/sqlite3.h" -d "${PROJECT_DIR}/third_party"
    rm -rf "${TMP_SQL}"
else
    echo "[3/4] SQLite amalgamation already present."
fi

echo "[4/4] Building ps5-pin-locker.elf and websrv package..."
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
make -C "${PROJECT_DIR}" clean package
echo "Build complete:"
ls -lh "${PROJECT_DIR}/ps5-pin-locker.elf" "${PROJECT_DIR}/dist/websrv/PS5PinLocker/eboot.elf"
