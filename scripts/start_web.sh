#!/usr/bin/env bash
set -euo pipefail

HOST_ADDR="127.0.0.1"
WS_PORT="8765"
WEB_PORT="3000"
DEV_MODE=0
REBUILD=0
NO_BROWSER=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --host) HOST_ADDR="$2"; shift 2 ;;
    --ws-port) WS_PORT="$2"; shift 2 ;;
    --web-port) WEB_PORT="$2"; shift 2 ;;
    --dev) DEV_MODE=1; shift ;;
    --rebuild) REBUILD=1; shift ;;
    --no-browser) NO_BROWSER=1; shift ;;
    *) echo "Unknown option: $1"; exit 1 ;;
  esac
done

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${REPO_ROOT}/build"
FRONTEND_DIR="${REPO_ROOT}/frontend"

PYTHON_BIN="${PYTHON_BIN:-python3}"
command -v "$PYTHON_BIN" >/dev/null 2>&1 || PYTHON_BIN="python"
for cmd in "$PYTHON_BIN" node npm; do
  command -v "$cmd" >/dev/null 2>&1 || { echo "[ERROR] Required tool '$cmd' not found in PATH."; exit 1; }
done

# 1. Build C++17 + OpenMP Core if shared library is missing
if [[ "$REBUILD" -eq 1 ]] || { [[ ! -f "${BUILD_DIR}/libgridform_hybrid.so" ]] && [[ ! -f "${BUILD_DIR}/libgridform_hybrid.dylib" ]]; }; then
  echo "[GridFormLab] Building C++17/OpenMP hybrid core..."
  command -v cmake >/dev/null 2>&1 || { echo "[ERROR] cmake not found in PATH."; exit 1; }
  cmake -S "$REPO_ROOT" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release
  cmake --build "$BUILD_DIR" -j
fi

# 2. Ensure Python dependencies are installed
export PYTHONPATH="${REPO_ROOT}:${REPO_ROOT}/python${PYTHONPATH:+:${PYTHONPATH}}"
if ! "$PYTHON_BIN" -c "import numpy, websockets, gfl_hybrid" >/dev/null 2>&1; then
  echo "[GridFormLab] Installing Python packages (numpy, websockets, gfl_hybrid)..."
  "$PYTHON_BIN" -m pip install --upgrade numpy websockets
  "$PYTHON_BIN" -m pip install -e "$REPO_ROOT" --no-build-isolation --no-deps
fi

# 3. Install frontend packages & build production bundle
if [[ ! -d "${FRONTEND_DIR}/node_modules" ]]; then
  echo "[GridFormLab] Installing frontend packages (npm install)..."
  (cd "$FRONTEND_DIR" && npm install)
fi

WS_URL="ws://${HOST_ADDR}:${WS_PORT}/ws"
HEALTH_URL="http://${HOST_ADDR}:${WS_PORT}/health"
WEB_URL="http://${HOST_ADDR}:${WEB_PORT}"

if [[ "$DEV_MODE" -eq 0 ]] && { [[ "$REBUILD" -eq 1 ]] || [[ ! -f "${FRONTEND_DIR}/.next/BUILD_ID" ]]; }; then
  echo "[GridFormLab] Building Next.js production bundle..."
  (cd "$FRONTEND_DIR" && NEXT_PUBLIC_WS_URL="$WS_URL" npm run build)
fi

WS_PID=""
WEB_PID=""
cleanup() {
  echo ""
  echo "[GridFormLab] Shutting down servers..."
  [[ -n "$WEB_PID" ]] && kill "$WEB_PID" 2>/dev/null || true
  [[ -n "$WS_PID" ]] && kill "$WS_PID" 2>/dev/null || true
}
trap cleanup INT TERM EXIT

echo "[GridFormLab] Starting Python WebSocket backend on ${WS_URL} ..."
(cd "$REPO_ROOT" && "$PYTHON_BIN" -m backend.server --host "$HOST_ADDR" --port "$WS_PORT") &
WS_PID=$!

for _ in $(seq 1 60); do
  if curl -fsS "$HEALTH_URL" >/dev/null 2>&1; then break; fi
  sleep 0.35
done

echo "[GridFormLab] Starting Next.js Web Studio on ${WEB_URL} ..."
if [[ "$DEV_MODE" -eq 1 ]]; then
  (cd "$FRONTEND_DIR" && NEXT_PUBLIC_WS_URL="$WS_URL" npx next dev --hostname "$HOST_ADDR" --port "$WEB_PORT") &
else
  (cd "$FRONTEND_DIR" && NEXT_PUBLIC_WS_URL="$WS_URL" npx next start --hostname "$HOST_ADDR" --port "$WEB_PORT") &
fi
WEB_PID=$!

for _ in $(seq 1 80); do
  if curl -fsS "$WEB_URL" >/dev/null 2>&1; then break; fi
  sleep 0.35
done

echo "============================================================"
echo "  GridFormLab-Hybrid Web Studio is RUNNING"
echo "  Web Studio : ${WEB_URL}/simulation"
echo "  Backend WS : ${WS_URL}"
echo "  Press Ctrl+C to stop both servers cleanly."
echo "============================================================"

if [[ "$NO_BROWSER" -eq 0 ]]; then
  if command -v open >/dev/null 2>&1; then
    open "${WEB_URL}/simulation" >/dev/null 2>&1 || true
  elif command -v xdg-open >/dev/null 2>&1; then
    xdg-open "${WEB_URL}/simulation" >/dev/null 2>&1 || true
  fi
fi

wait "$WS_PID" "$WEB_PID"
