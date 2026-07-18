#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"
exec ./build-ubuntu/DDNet-Server -f ./myServerconfig.cfg
