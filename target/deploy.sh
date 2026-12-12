#!/bin/sh
# Copy Steady to a QNX target over ssh (runs on the development host).
#   TARGET=192.168.122.50 sh target/deploy.sh          # or TARGET=localhost PORT=2222
#   CLIPS=host/data/pads_clips TARGET=... sh target/deploy.sh   # your own clips
# Uses tar over ssh, so the target needs only sshd and tar. Everything is
# chowned to root: tar keeps the host uid (1000 = qnxuser on the stock image),
# and root-run programs must not be replaceable by an ordinary user.
# SPDX-License-Identifier: Apache-2.0
set -eu
: "${TARGET:?set TARGET to the target address}"
PORT=${PORT:-22}
USER_AT=${TARGET_USER:-root}@$TARGET
ARCH=${ARCH:-x86_64}
CLIPS=${CLIPS:-clips}
DEST=${DEST:-/data/steady}
cd "$(dirname "$0")/.."

[ -d "build/qnx-$ARCH/bin" ] || { echo "deploy: build first: make qnx" >&2; exit 1; }
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
chmod 755 "$STAGE"   # tar copies this mode onto $DEST; mktemp's 700 would lock out the AI's uid
mkdir -p "$STAGE/bin" "$STAGE/clips" "$STAGE/tests"
cp build/qnx-$ARCH/bin/* "$STAGE/bin/"
cp "$CLIPS"/*.stc "$STAGE/clips/"
cp target/run-demo.sh target/stop-demo.sh "$STAGE/"
cp target/tests/*.sh "$STAGE/tests/"
echo "deploy: $(ls "$STAGE/bin" | wc -l) programs, $(ls "$STAGE/clips" | wc -l) clips -> $USER_AT:$DEST"
tar -C "$STAGE" -cf - . | ssh -p "$PORT" "$USER_AT" "mkdir -p $DEST && cd $DEST && tar -xf - && chown -R 0:0 . && chmod 755 . bin bin/* && uname -a"
echo "deploy: done. Start with: ssh -p $PORT $USER_AT sh $DEST/run-demo.sh"
