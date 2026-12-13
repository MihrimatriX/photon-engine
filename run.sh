#!/usr/bin/env bash
# run.sh — Derlenmiş uygulamayı kök klasörden başlatır (önce ./setup.sh).
#   ./run.sh [model ya da proje]        masaüstü uygulaması (photon_app)
#   ./run.sh --cli <photon_render seçenekleri>   arayüzsüz render (photon_render)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD="$ROOT/build/fetch-release"
if [[ "${1:-}" == "--cli" ]]; then
    shift
    exe="$BUILD/photon_render"
else
    exe="$BUILD/src/app/photon_app"
fi
if [[ ! -x "$exe" ]]; then
    echo "Bulunamadı: $exe — önce ./setup.sh çalıştırın." >&2
    exit 1
fi
exec "$exe" "$@"
