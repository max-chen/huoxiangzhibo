#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/chengge-native-tests.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
python3 "$ROOT/tests/make_fixtures.py" "$TMP/fixtures"
FLAGS=(-g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer)
DEFS=(-DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_DEFLATE_APIS -DMINIZ_NO_ZLIB_APIS -DMINIZ_NO_STDIO)
clang "${FLAGS[@]}" "${DEFS[@]}" -I"$ROOT/third_party/miniz" -c "$ROOT/third_party/miniz/chengge_miniz_tinfl.c" -o "$TMP/inflate.o"
clang++ -std=c++17 -Wall -Wextra -Werror "${FLAGS[@]}" "${DEFS[@]}" -I"$ROOT/core" -I"$ROOT/third_party/miniz" \
  "$ROOT/tests/core_tests.cpp" "$ROOT"/core/*.cpp "$TMP/inflate.o" -o "$TMP/tests"
# Non-instrumented protocol compile catches large local inflater allocations.
clang++ -std=c++17 -O1 -Wframe-larger-than=4096 -Werror "${DEFS[@]}" -I"$ROOT/core" -I"$ROOT/third_party/miniz" \
  -c "$ROOT/core/protocol.cpp" -o "$TMP/protocol-stack-check.o"
LEAKS=1
if [[ "$(uname -s)" == Darwin ]]; then LEAKS=0; fi # Apple ASan does not support LeakSanitizer.
ASAN_OPTIONS=detect_leaks="$LEAKS" UBSAN_OPTIONS=halt_on_error=1 "$TMP/tests" "$TMP/fixtures" "$TMP"

clang++ -std=c++17 -Wall -Wextra -Werror "${FLAGS[@]}" -I"$ROOT/core" "$ROOT/tests/screen_tests.cpp" "$ROOT/core/screen.cpp" -o "$TMP/screen-tests"
ASAN_OPTIONS=detect_leaks="$LEAKS" UBSAN_OPTIONS=halt_on_error=1 "$TMP/screen-tests"

clang++ -std=c++17 -Wall -Wextra -Werror "${FLAGS[@]}" -I"$ROOT/tests/http_mock" -I"$ROOT/main" "$ROOT/tests/dashboard_http_tests.cpp" -o "$TMP/dashboard-http-tests"
ASAN_OPTIONS=detect_leaks="$LEAKS" UBSAN_OPTIONS=halt_on_error=1 "$TMP/dashboard-http-tests"

clang++ -std=c++17 -Wall -Wextra -Werror "${FLAGS[@]}" -I"$ROOT/tests/http_mock" -I"$ROOT/main" -I"$ROOT/core" "$ROOT/tests/dashboard_access_tests.cpp" -o "$TMP/dashboard-access-tests"
ASAN_OPTIONS=detect_leaks="$LEAKS" UBSAN_OPTIONS=halt_on_error=1 "$TMP/dashboard-access-tests"

clang++ -std=c++17 -Wall -Wextra -Werror "${FLAGS[@]}" "${DEFS[@]}" -I"$ROOT/core" -I"$ROOT/third_party/miniz" "$ROOT/tests/wifi_tests.cpp" "$ROOT/core/wifi.cpp" "$ROOT/core/protocol.cpp" "$TMP/inflate.o" -o "$TMP/wifi-tests"
ASAN_OPTIONS=detect_leaks="$LEAKS" UBSAN_OPTIONS=halt_on_error=1 "$TMP/wifi-tests"

CRYPTO=()
if [[ "$(uname -s)" == Darwin ]]; then CRYPTO=(-Wno-deprecated-declarations); else CRYPTO=(-lcrypto); fi
clang++ -std=c++17 -Wall -Wextra -Werror "${FLAGS[@]}" -I"$ROOT/core" "$ROOT/tests/signature_tests.cpp" "$ROOT/core/signature.cpp" "${CRYPTO[@]}" -o "$TMP/signature-tests"
ASAN_OPTIONS=detect_leaks="$LEAKS" UBSAN_OPTIONS=halt_on_error=1 "$TMP/signature-tests" "$ROOT/tests/signature_vectors.txt" "$ROOT/tests/canonical_signature_vectors.txt"

python3 "$ROOT/tests/test_inflater_link.py"

clang++ -std=c++17 -Wall -Wextra -Werror "${FLAGS[@]}" -I"$ROOT/tests/json_mock" -I"$ROOT/main" "$ROOT/tests/json_memory_tests.cpp" -o "$TMP/json-memory-tests"
ASAN_OPTIONS=detect_leaks="$LEAKS" UBSAN_OPTIONS=halt_on_error=1 "$TMP/json-memory-tests"

# Use the exact cJSON implementation linked into firmware, not a parser mock.
CJSON="$ROOT/managed_components/espressif__cjson/cJSON"
clang "${FLAGS[@]}" -I"$CJSON" -c "$CJSON/cJSON.c" -o "$TMP/cjson.o"
clang++ -std=c++17 -Wall -Wextra -Werror "${FLAGS[@]}" "${DEFS[@]}" -I"$CJSON" -I"$ROOT/core" -I"$ROOT/main" -I"$ROOT/third_party/miniz" \
  "$ROOT/tests/controls_voice_tests.cpp" "$ROOT"/core/*.cpp "$TMP/inflate.o" "$TMP/cjson.o" -o "$TMP/controls-voice-tests"
ASAN_OPTIONS=detect_leaks="$LEAKS" UBSAN_OPTIONS=halt_on_error=1 "$TMP/controls-voice-tests"
