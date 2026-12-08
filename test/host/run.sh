#!/usr/bin/env bash
# Host tests for the JSON and config-poll parsers, the toggle switch / Hue queue rules and the Bridge subnet scan rules: plain C++ built with the PC's compiler, no
# board. CI (build.yml) runs this with SANITIZE=1. Locally: test/host/run.sh
# (CXX picks the compiler, default g++).
set -euo pipefail
cd "$(dirname "$0")/../.."

CXX="${CXX:-g++}"
FLAGS=(-std=gnu++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-function)
if [ "${SANITIZE:-0}" = "1" ]; then
  FLAGS+=(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
fi
OUT_DIR="${OUT_DIR:-build/host-tests}"
mkdir -p "$OUT_DIR"

# Stubs first, so <Arduino.h> and friends resolve to test/host/stubs.
$CXX "${FLAGS[@]}" -I test/host/stubs -I . test/host/test_parsers.cpp -o "$OUT_DIR/test_parsers"
"$OUT_DIR/test_parsers"

# Home Wi-Fi networks (list, sealed blobs, join rules, USB lines). The sealed-blob tests open
# WebCrypto vectors with OpenSSL's libcrypto (libssl-dev on the runner); the board uses mbedTLS.
if ! printf '#include <openssl/evp.h>\n#include <openssl/kdf.h>\n' | $CXX -x c++ -E - >/dev/null 2>&1; then
  echo "test_wifi needs the OpenSSL headers (libssl-dev)" >&2
  exit 1
fi
# Built twice: the erase rule for a dropped backup or removed role (wifi_cfg.h) with both values.
for erase in 0 1; do
  $CXX "${FLAGS[@]}" -DWIFI_ERASE_DROPPED_WITHOUT_SAME_ROLE=$erase -I test/host/stubs -I . test/host/test_wifi.cpp     -o "$OUT_DIR/test_wifi_$erase" -lcrypto
  "$OUT_DIR/test_wifi_$erase"
done
