#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Create a second context while the first is inside the driver. Linux only: the
# test stands in for functions that libwink imports. Needs no GPU.
# Usage: run-second-context.sh LIBWINK DAWN_PKG [OUT]
#   DAWN_PKG is what src/gallium/drivers/gex_wgpu/native/package-dawn.sh made.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
mesa=$(cd "$here/../../.." && pwd)
library=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
dawn=$(cd "$2" && pwd)
out=${3:-$(mktemp -d)}
mkdir -p "$out"
cc -std=gnu11 -O1 -g -Wall -Wextra -Werror -rdynamic -pthread \
   -I"$mesa/include" -I"$mesa/src/gallium/targets/wink-wasm" -I"$dawn/webgpu/include" \
   "$here/second_context.c" "$library" -L"$dawn/lib" -lwebgpu_dawn \
   -Wl,-rpath,"$(dirname "$library"):$dawn/lib" -o "$out/second-context"
"$out/second-context"
