#!/usr/bin/env bash
set -euo pipefail
apt-get update
apt-get install -y \
    libxcursor-dev \
    libxfixes-dev \
    libxi-dev \
    libxss-dev \
    libwayland-dev \
    libxkbcommon-dev \
    libdbus-1-dev \
    libudev-dev \
    libasound2-dev \
    libpulse-dev
