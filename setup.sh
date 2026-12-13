#!/usr/bin/env bash
# setup.sh — Temiz kurulum (Linux): tek komutla bağımlılıkları indirir, derler, testleri çalıştırır.
# Her şey bu klasörün içinde kalır: hazır paketler ve kaynaktan derlenenler third_party/ altına,
# derleme build/ altına, uygulamanın kullanıcı verisi (ayarlar, önbellek) photon-data/ altına.
# Dışarıdan gereken yalnız derleme araçlarıdır (derleyici, CMake, Ninja, Git, X11/OpenGL başlıkları);
# eksikse betik hangi paketi kuracağınızı söyler, kendisi sistem geneline bir şey kurmaz.
#
#   ./setup.sh                 # Embree + OIDN, derle, test et (~15 dk, 4 çekirdek)
#   ./setup.sh --full          # + OpenUSD/MaterialX/Hydra, OpenColorIO, OpenVDB, Open CASCADE (~1-1.5 saat, bir kez)
#   ./setup.sh --no-tests      # testleri atla
#   ./setup.sh --no-app        # yalnız motor ve photon_render (arayüz kitaplıkları gerekmez)
#   ./setup.sh --system-data   # kullanıcı verisi ~/.photon-engine'de kalsın (photon-data/ oluşturma)
#   ./setup.sh --clean         # build/ silinip baştan derlenir (--clean-all: third_party/ da)
#   ./setup.sh --jobs 8        # paralel derleme işi sayısı
# Sonra: ./run.sh  (masaüstü uygulaması)   ./run.sh --cli sahne.photon --out render.png
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
ROOT="$(pwd)"

FULL=0; TESTS=1; APP=1; PORTABLE=1; CLEAN=0; CLEAN_ALL=0
JOBS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --full) FULL=1 ;;
        --no-tests) TESTS=0 ;;
        --no-app) APP=0 ;;
        --system-data) PORTABLE=0 ;;
        --clean) CLEAN=1 ;;
        --clean-all) CLEAN=1; CLEAN_ALL=1 ;;
        --jobs) JOBS="$2"; shift ;;
        -h|--help) sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Bilinmeyen seçenek: $1 (yardım: ./setup.sh --help)" >&2; exit 2 ;;
    esac
    shift
done

step() { printf '\n\033[1m==> %s\033[0m\n' "$*"; }
fail() { printf '\033[31mHata: %s\033[0m\n' "$*" >&2; exit 1; }

# ── 1. Araçlar ───────────────────────────────────────────────────────────────────────────────
step "Araçlar denetleniyor"
missing=()
for tool in cmake ninja git curl tar; do command -v "$tool" >/dev/null 2>&1 || missing+=("$tool"); done
command -v g++ >/dev/null 2>&1 || command -v clang++ >/dev/null 2>&1 || missing+=("g++")
if [[ ${#missing[@]} -gt 0 ]]; then
    echo "Eksik araçlar: ${missing[*]}"
    echo "  Debian/Ubuntu: sudo apt install build-essential cmake ninja-build git curl"
    fail "derleme araçları eksik"
fi
cmake_version="$(cmake --version | head -1 | awk '{print $3}')"
if [[ "$(printf '%s\n3.21\n' "$cmake_version" | sort -V | head -1)" != "3.21" ]]; then
    fail "CMake $cmake_version eski; en az 3.21 gerekir"
fi
if [[ $APP -eq 1 ]]; then
    hdr_missing=()
    for h in X11/Xlib.h X11/extensions/Xrandr.h X11/extensions/Xinerama.h X11/Xcursor/Xcursor.h \
             X11/extensions/XInput2.h GL/gl.h; do
        [[ -f "/usr/include/$h" ]] || hdr_missing+=("$h")
    done
    if [[ ${#hdr_missing[@]} -gt 0 ]]; then
        echo "Masaüstü uygulaması için eksik başlıklar: ${hdr_missing[*]}"
        echo "  Debian/Ubuntu: sudo apt install libgl-dev libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev"
        echo "  Arayüzsüz kurulum için: ./setup.sh --no-app"
        fail "arayüz kitaplıklarının başlıkları eksik"
    fi
fi
echo "CMake $cmake_version, Ninja $(ninja --version), $JOBS iş"

# ── 2. Temizlik ──────────────────────────────────────────────────────────────────────────────
if [[ $CLEAN -eq 1 ]]; then
    step "build/ siliniyor"
    rm -rf "$ROOT/build"
    if [[ $CLEAN_ALL -eq 1 ]]; then
        step "third_party/ siliniyor"
        rm -rf "$ROOT/third_party"
    fi
fi

# ── 3. Bağımlılıklar (third_party/) ──────────────────────────────────────────────────────────
step "Embree ve Open Image Denoise (hazır paketler → third_party/)"
bash scripts/fetch_deps.sh
if [[ $FULL -eq 1 ]]; then
    step "OpenUSD + MaterialX + OpenSubdiv + oneTBB (kaynaktan → third_party/; uzun sürer, bir kez)"
    JOBS="$JOBS" bash scripts/build_usd.sh
    step "OpenColorIO (kaynaktan → third_party/ocio)"
    JOBS="$JOBS" bash scripts/build_ocio.sh
    step "OpenVDB (kaynaktan → third_party/openvdb)"
    JOBS="$JOBS" bash scripts/build_openvdb.sh
    step "Open CASCADE (kaynaktan → third_party/occt)"
    JOBS="$JOBS" bash scripts/build_occt.sh
fi

# ── 4. Yapılandır ve derle (build/fetch-release) ─────────────────────────────────────────────
step "Yapılandırılıyor (diğer bağımlılıklar sabit sürümlerle build/ altına iner)"
app_flag="-DPHOTON_BUILD_APP=ON"
[[ $APP -eq 1 ]] || app_flag="-DPHOTON_BUILD_APP=OFF"
cfg_log="$ROOT/build/setup-configure.log"
mkdir -p "$ROOT/build"
if ! cmake --preset fetch-release -DGLFW_BUILD_WAYLAND=OFF "$app_flag" > "$cfg_log" 2>&1; then
    tail -30 "$cfg_log"
    fail "yapılandırma başarısız (ayrıntı: build/setup-configure.log)"
fi
grep -E ': found|not found|disabled' "$cfg_log" | sed 's/^-- /  /' || true

step "Derleniyor"
cmake --build --preset fetch-release -j "$JOBS"

# ── 5. Kullanıcı verisi: taşınabilir klasör ──────────────────────────────────────────────────
if [[ $PORTABLE -eq 1 ]]; then
    mkdir -p "$ROOT/photon-data"
fi

# ── 6. Testler ───────────────────────────────────────────────────────────────────────────────
if [[ $TESTS -eq 1 ]]; then
    step "Testler"
    ctest --preset fetch-release --output-on-failure --timeout 900
fi

# ── 7. Özet ──────────────────────────────────────────────────────────────────────────────────
step "Kurulum tamam"
have() { [[ -e "$ROOT/third_party/$1" ]] && echo "var" || echo "yok (./setup.sh --full)"; }
cat <<SUMMARY
  Kök klasör         : $ROOT
  Embree, OIDN       : third_party/embree, third_party/oidn
  OpenUSD + MaterialX: $(have usd)
  OpenColorIO        : $(have ocio)
  OpenVDB            : $(have openvdb)
  Open CASCADE (CAD) : $(have occt)
  Kullanıcı verisi   : $([[ -d "$ROOT/photon-data" ]] && echo "photon-data/ (taşınabilir)" || echo "~/.photon-engine")

  Masaüstü uygulaması: ./run.sh
  Komut satırı       : ./run.sh --cli bench/scenes/showcase.photon --res 1280x720 --spp 64 --out render.png
  Her şeyi kaldırmak : bu klasörü silmek yeterlidir (sistemde başka iz kalmaz).
SUMMARY
