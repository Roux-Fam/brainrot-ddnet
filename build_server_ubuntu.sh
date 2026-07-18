#!/usr/bin/env bash
set -euo pipefail

cmake -S . -B build-ubuntu -G Ninja \
	-DCMAKE_BUILD_TYPE=Release \
	-DCLIENT=OFF \
	-DTOOLS=OFF \
	-DVIDEORECORDER=OFF \
	-DVULKAN=OFF \
	-DAUTOUPDATE=OFF

cmake --build build-ubuntu --target game-server braintee_data_sync --config Release
