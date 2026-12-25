#!/usr/bin/env bash
# Format 2 device packaging entrypoint for Xiaomi 17 Ultra (nezha, SM8850).
# Requires local vendor firmware (proprietary-files.txt) and local Apple IPSW inputs.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DEVICE_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
UNIXNU_DIR="${UNIXNU_DIR:-$DEVICE_DIR/../UniXNU}"
OS_PROFILE="27"
INIT_DATA=0
SKIP_EXTRACT=0
CHECK_ONLY=0

usage() {
  cat <<'EOF'
Usage: scripts/package.sh [options]
  --os <27|17>       Target OS profile (default: 27 -> ipados-27.0.1-24A446)
  --unixnu <dir>     Path to UniXNU core checkout (default: ../UniXNU)
  --init-data        Initialize a fresh Data seed
  --skip-extract     Skip vendor firmware extraction (use pre-staged .cache/firmware)
  --check-only       Run defconfig, fetch, status, tree and porting-record check only
EOF
}

while [ $# -gt 0 ]; do
  case "$1" in
    --os) OS_PROFILE="$2"; shift 2 ;;
    --unixnu) UNIXNU_DIR="$2"; shift 2 ;;
    --init-data) INIT_DATA=1; shift ;;
    --skip-extract) SKIP_EXTRACT=1; shift ;;
    --check-only) CHECK_ONLY=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage; exit 1 ;;
  esac
done

case "$OS_PROFILE" in
  27|ipados-27.0.1-24A446)
    DEFCONFIG="nezha_ios27_defconfig"
    OS_FLAG="ipados-27.0.1-24A446"
    ;;
  17|ipados-17.7.11-21H461)
    DEFCONFIG="nezha_defconfig"
    OS_FLAG="ipados-17.7.11-21H461"
    ;;
  *)
    echo "Unsupported --os profile: $OS_PROFILE (expected 27 or 17)" >&2
    exit 1
    ;;
esac

if [ ! -x "$UNIXNU_DIR/unixnu" ]; then
  echo "UniXNU checkout not found at: $UNIXNU_DIR" >&2
  exit 1
fi

if [ "$SKIP_EXTRACT" = "0" ] && [ ! -d "$DEVICE_DIR/.cache/firmware" ]; then
  echo "Missing .cache/firmware/. Stage local device firmware listed in proprietary-files.txt first, or pass --skip-extract." >&2
  exit 1
fi

cd "$UNIXNU_DIR"
./unixnu defconfig "$DEFCONFIG" -D "$DEVICE_DIR" --os "$OS_FLAG"
./unixnu fetch -D "$DEVICE_DIR" --os "$OS_FLAG"
./unixnu status --json -D "$DEVICE_DIR" --os "$OS_FLAG" >/dev/null
./unixnu tree -D "$DEVICE_DIR" --os "$OS_FLAG"
python3 scripts/porting-record.py check --device "$DEVICE_DIR"

if [ "$CHECK_ONLY" = "1" ]; then
  echo "nezha Format 2 check-only completed for $OS_FLAG ($DEFCONFIG)."
  exit 0
fi

./unixnu build kernel -D "$DEVICE_DIR" --os "$OS_FLAG"
if [ "$INIT_DATA" = "1" ]; then
  ./unixnu build payload -D "$DEVICE_DIR" --os "$OS_FLAG" --init-data
else
  ./unixnu build payload -D "$DEVICE_DIR" --os "$OS_FLAG"
fi
./unixnu build bootimg -D "$DEVICE_DIR" --os "$OS_FLAG"
