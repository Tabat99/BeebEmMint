#!/usr/bin/env bash
set -euo pipefail

packages=(
    build-essential cmake pkg-config patch
    libx11-dev libxext-dev libxcursor-dev libxi-dev libxfixes-dev libxrandr-dev
    libxrender-dev libxss-dev libxtst-dev libgl-dev libegl-dev
    libwayland-dev libxkbcommon-dev libdecor-0-dev libasound2-dev
    qt6-base-dev qt6-wayland libarchive-dev
)

case "${1:-}" in
    '') ;;
    --packaging) packages+=(curl qmake6 dpkg-dev) ;;
    -h|--help)
        printf 'Usage: %s [--packaging]\n' "${0##*/}"
        printf 'Install missing build dependencies. Add --packaging for AppImage and DEB tools.\n'
        exit 0
        ;;
    *)
        printf 'Unknown option: %s. See --help.\n' "$1" >&2
        exit 2
        ;;
esac
if (( $# > 1 )); then
    printf 'Expected at most one option. See --help.\n' >&2
    exit 2
fi

missing=()
for package in "${packages[@]}"; do
    status="$(dpkg-query -W -f='${db:Status-Status}' "$package" 2>/dev/null)" || status=
    if [[ $status != installed ]]; then
        missing+=("$package")
    fi
done

if (( ${#missing[@]} == 0 )); then
    printf 'All requested dependencies are already installed.\n'
    exit 0
fi

printf 'Missing packages: %s\n' "${missing[*]}"
if (( EUID == 0 )); then
    apt-get install "${missing[@]}"
else
    sudo apt-get install "${missing[@]}"
fi
