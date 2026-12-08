#!/usr/bin/env bash
set -euo pipefail

project_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
build_dir="$project_dir/build"

if [[ ${1:-} == --help || ${1:-} == -h ]]; then
    printf 'Usage: %s [Release|Debug|RelWithDebInfo|MinSizeRel]\n' "${0##*/}"
    printf 'Builds the Qt and SDL frontends. Qt 6 Widgets development files are required.\n'
    exit 0
fi

config="${1:-Release}"
if (( $# > 1 )); then
    printf 'Expected at most one build configuration. See --help.\n' >&2
    exit 2
fi
case "$config" in
    Release|Debug|RelWithDebInfo|MinSizeRel) ;;
    *)
        printf 'Unknown build configuration: %s\n' "$config" >&2
        exit 2
        ;;
esac

if ! command -v cmake >/dev/null || ! command -v ctest >/dev/null; then
    printf 'Install CMake 3.24 or newer (including CTest) and try again.\n' >&2
    exit 1
fi

cmake -S "$project_dir" -B "$build_dir" -DCMAKE_BUILD_TYPE="$config" -DBEEBEMMINT_QT=ON
cmake --build "$build_dir" --config "$config" --parallel
ctest --test-dir "$build_dir" -C "$config" --output-on-failure

printf 'Launch BeebEmMint with menus: %q\n' "$build_dir/BeebEmMintQt"
