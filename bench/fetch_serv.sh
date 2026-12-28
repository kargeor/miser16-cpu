#!/bin/sh
# Both datapath widths live in this one upstream repository. Never change an
# existing checkout, even if its revision differs from the benchmark pin.
set -eu
cd "$(dirname "$0")/.."
COMMIT=f200eb2ed7b69ac1c6b8eddd47654522aeee5ce8
mkdir -p build
if [ ! -e build/serv ]; then
    git clone -q --no-checkout https://github.com/olofk/serv.git build/serv
    git -C build/serv checkout -q --detach "$COMMIT"
fi
if [ ! -e build/serv/.git ] || [ "$(git -C build/serv rev-parse HEAD)" != "$COMMIT" ] ||
   ! git -C build/serv diff --quiet HEAD -- rtl LICENSE; then
    echo "Expected clean SERV RTL and LICENSE at $COMMIT. Move build/serv aside to fetch a fresh copy." >&2
    exit 1
fi
echo "$COMMIT"
