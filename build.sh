#!/usr/bin/env bash
#
# Build all four Airnut firmware variants:
#   GEN1/1S x ESP32-C5/C6
#
# Usage:
#   . $IDF_PATH/export.sh
#   ./build.sh
#
set -euo pipefail
cd "$(dirname "$0")"

if ! command -v idf.py >/dev/null 2>&1; then
    if [ -n "${IDF_PATH:-}" ] && [ -f "$IDF_PATH/export.sh" ]; then
        # shellcheck disable=SC1091
        . "$IDF_PATH/export.sh" >/dev/null
    else
        echo "error: idf.py not found. Run '. \$IDF_PATH/export.sh' first." >&2
        exit 1
    fi
fi

MODELS=("GEN1" "1S")
TARGETS=("esp32c5" "esp32c6")

for model in "${MODELS[@]}"; do
    for target in "${TARGETS[@]}"; do
        lower_model="$(echo "$model" | tr '[:upper:]' '[:lower:]')"
        build_dir="build/${lower_model}-${target}"
        echo
        echo "==== ${model} / ${target} -> ${build_dir} ===="
        # sdkconfig is shared between build directories by default, so a
        # leftover from the previous target would abort the next configure.
        rm -f sdkconfig sdkconfig.old
        idf.py -B "$build_dir" \
               -DIDF_TARGET="$target" \
               -DAIRNUT_MODEL="$model" \
               build
        echo "---- ${build_dir}/airnut.bin"
    done
done

echo
echo "All four builds finished:"
for model in "${MODELS[@]}"; do
    lower_model="$(echo "$model" | tr '[:upper:]' '[:lower:]')"
    for target in "${TARGETS[@]}"; do
        echo "  build/${lower_model}-${target}/airnut.bin"
    done
done
