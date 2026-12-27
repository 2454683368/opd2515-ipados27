#!/usr/bin/env bash
# Run with bash on an Apple Silicon VM. WORK_ROOT/UniXNU is a disposable checkout.
set -euo pipefail

DEVICE=$(cd "$(dirname "$0")/.." && pwd -P)
DATA_GIB=${DATA_GIB:-96}
CORE_REF=${CORE_REF:-29bda127675797754559704bbfac1e1219ca5abe}
WORK_ROOT=${WORK_ROOT:-"$PWD/../opd2515-cloud-build"}
SKIP_BOOTIMG=${SKIP_BOOTIMG:-0}
[[ $DATA_GIB =~ ^[1-9][0-9]*$ && $SKIP_BOOTIMG =~ ^[01]$ ]] || exit 2
mkdir -p "$WORK_ROOT"
WORK_ROOT=$(cd "$WORK_ROOT" && pwd -P)
OUT_STAGE=${OUT_STAGE:-"$WORK_ROOT/stage-out"}
[[ $OUT_STAGE = /* ]] || OUT_STAGE="$PWD/$OUT_STAGE"
export UNIXNU_IPSW_JOBS=${UNIXNU_IPSW_JOBS:-16}

sysctl machdep.cpu.brand_string hw.ncpu hw.memsize
sw_vers
df -h "$WORK_ROOT"
ls -d /Applications/Xcode*.app || true
unset DEVELOPER_DIR
for developer in /Applications/Xcode_26.6.app/Contents/Developer \
    /Applications/Xcode-26.6.app/Contents/Developer \
    "$(xcode-select -p || true)" /Applications/Xcode*.app/Contents/Developer; do
    if [[ -x "$developer/usr/bin/xcodebuild" ]] &&
        DEVELOPER_DIR="$developer" xcrun --sdk iphoneos --show-sdk-version >/dev/null 2>&1; then
        export DEVELOPER_DIR="$developer"
        break
    fi
done
echo "DEVELOPER_DIR=${DEVELOPER_DIR:?No Xcode with iPhoneOS SDK found}"
xcodebuild -version
echo "iPhoneOS SDK $(xcrun --sdk iphoneos --show-sdk-version)"
python3 --version
bash -n "$DEVICE/scripts/build-opd2515-cloud-macos.sh"
PYTHONPYCACHEPREFIX="$WORK_ROOT/pycache" python3 -m py_compile "$DEVICE/scripts/stage-auth-music-addon.py"
if [[ -z ${UNIXNU_UNIQUE_CHIP_ID:-} ]]; then
    echo "WARNING: generating ephemeral chip ID for this build only" >&2
    UNIXNU_UNIQUE_CHIP_ID=$(python3 -c 'import secrets; print(secrets.token_hex(4).upper())')
fi
[[ $UNIXNU_UNIQUE_CHIP_ID =~ ^[[:xdigit:]]{8}$ ]] || {
    echo "UNIXNU_UNIQUE_CHIP_ID must contain eight hex digits" >&2
    exit 2
}
export UNIXNU_UNIQUE_CHIP_ID

export HOMEBREW_NO_AUTO_UPDATE=1 HOMEBREW_NO_ENV_HINTS=1
for tool in dtc llvm lld cmake ninja nasm unifdef mtools glslang bison shaderc spirv-tools blacktop/tap/ipsw; do
    brew list --versions "${tool##*/}" >/dev/null 2>&1 || brew install "$tool"
done
export PATH="$(brew --prefix llvm)/bin:$(brew --prefix lld)/bin:$(brew --prefix bison)/bin:$HOME/.cargo/bin:$PATH"
if ! command -v rustup >/dev/null 2>&1; then
    curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh -s -- -y --profile minimal --default-toolchain none
    export PATH="$HOME/.cargo/bin:$PATH"
fi
rustup toolchain install 1.98.0 --profile minimal --component rust-src
cargo +1.98.0 --version

cd "$WORK_ROOT"
# Isolate UniXNU public GitHub clones/submodules from any cloud VM global insteadOf rewrites.
CLEAN_GITCONFIG="$WORK_ROOT/.gitconfig-public"
cat > "$CLEAN_GITCONFIG" <<'EOF'
[user]
	name = opd2515-build
	email = opd2515-build@local
[safe]
	directory = *
EOF
export GIT_CONFIG_GLOBAL="$CLEAN_GITCONFIG"
repo=https://github.com/GuangYiDing/UniXNU.git
if [[ ! -d UniXNU/.git ]]; then
    git clone --no-checkout --depth 1 "$repo" UniXNU
fi
cd UniXNU
[[ $(git remote get-url origin) == "$repo" ]] || { echo "Unexpected checkout origin" >&2; exit 1; }
git fetch --depth 1 origin "$CORE_REF"
git checkout --force --detach FETCH_HEAD
git submodule sync --recursive
git submodule update --init --recursive --force
for patch in "$DEVICE"/patches/unixnu/*.patch; do
    [[ -f $patch ]] && git apply --index "$patch"
done
for patch in "$DEVICE"/patches/xnuprelink/*.patch; do
    [[ -f $patch ]] && git -C kits/XnuPrelink apply --index "$patch"
done

DIR="$PWD/out/opd2515/ipados-27.0.1-24A446/opd2515_ipados27"
RT_DIR="$DIR/runtime"
IPSW="$PWD/out/ipsw/24A446"
SEED="$PWD/build/opd2515-data-${DATA_GIB}g.dbr"
CFG="$DEVICE/configs/opd2515_ipados27_defconfig"
TMP_BUILD=$(mktemp -d "$WORK_ROOT/build.XXXXXXXX")
cleanup() {
    if [[ -f "$TMP_BUILD/original" ]]; then
        cp -p "$TMP_BUILD/original" "$CFG" || return 1
    fi
    rm -rf "$TMP_BUILD"
    rm -f "$IPSW"/*.dmg*
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
unixnu_cmd() {
    ./unixnu "$@" -D "$DEVICE" --os 27 --local-module "soc:sm8845=$DEVICE/soc/sm8845"
}
rm -f "$DIR/xnu-inputs.json"
unixnu_cmd defconfig opd2515_ipados27_defconfig
unixnu_cmd fetch
mkdir -p build
seed_args=(--unixnu . --output "$SEED" --gib "$DATA_GIB" --build 24A446 --skip-setup)
if [[ -f "$SEED" ]]; then
    python3 "$DEVICE/scripts/build-opd2515-data-seed.py" "${seed_args[@]}" --if-missing
else
    url=https://updates.cdn-apple.com/2026FallFCS/6074e110-d48d-40c2-b0e8-b611520941a3/iPad17,1,iPad17,2,iPad17,3,iPad17,4_27.0.1_24A446_Restore.ipsw
    ipsw extract --remote --dmg fs --output "$TMP_BUILD" "$url"
    aea=$(find "$TMP_BUILD" -type f -name '*.dmg.aea' -print | sed -n '1p')
    ipsw fw aea --output "$TMP_BUILD" "${aea:?Missing OS AEA}"
    rm -f "$aea"
    dmg=$(find "$TMP_BUILD" -type f -name '*.dmg' -print | sed -n '1p')
    python3 "$DEVICE/scripts/build-opd2515-data-seed.py" "${seed_args[@]}" --os-image "${dmg:?Missing OS DMG}"
    rm -f "$dmg"
fi
cp -p "$CFG" "$TMP_BUILD/backup"
mv "$TMP_BUILD/backup" "$TMP_BUILD/original"
python3 - "$SEED.json" "$CFG" <<'PY'
import json, re, sys, uuid
from pathlib import Path
value = json.loads(Path(sys.argv[1]).read_text())["uuid"]
uuid.UUID(value)
path = Path(sys.argv[2])
line = f'CONFIG_XNU_OWNER_DATA_VOLUME_UUID="{value}"'
text, count = re.subn(r"^CONFIG_XNU_OWNER_DATA_VOLUME_UUID=.*$", line, path.read_text(), flags=re.M)
path.write_text(text if count else text + "\n" + line + "\n")
print(line)
PY
unixnu_cmd defconfig opd2515_ipados27_defconfig
unixnu_cmd tree
unixnu_cmd ipsw fetch
unixnu_cmd build kernel
python3 - "$DIR/kernel/kernel.json" <<'PY'
import json, sys
from pathlib import Path
info = json.loads(Path(sys.argv[1]).read_text())
slide = int(str(info["collection_slide"]), 0)
critical = {slide + addr for addr in (0xfffffe000b4424c4, 0xfffffe000ad94128, 0xfffffe000ad94e9c)}
stubs = [int(str(addr), 0) for group in info["stubbed"].values() for addr in group]
missing = sum(map(len, info["missing"].values()))
hits = sorted(map(hex, critical.intersection(stubs)))
print(f"Prelink: {len(stubs)} stubbed, {missing} missing, critical hits {hits}")
if hits or len(stubs) > 60 or missing > 4:
    raise SystemExit("Prelink quality gate failed. Check Xcode and 24A446 anchors.")
PY
if [[ $SKIP_BOOTIMG == 1 ]]; then
    echo "Kernel ready in $DIR/kernel. Skipping boot image and kit."
    exit 0
fi

unixnu_cmd build package
edk=$(find "$PWD/out/feeds" -maxdepth 1 -type d -name 'mu_basecore-*' -print | sed -n '1p')
UNIXNU_EDK2="${edk:?Missing mu_basecore}" CONF_PATH="$DIR/package/Build/Conf" \
    CLANG_BIN="$DIR/toolchain/" JOBS="$(sysctl -n hw.ncpu)" \
    bash "$DIR/tree/scripts/build-darwinboot.sh"

# Board runtime includes Turnip, AdrenoMetal, AppSync, ShengAudio and QcaBluetooth.
unixnu_cmd build runtime --data-ramdisk "$SEED"
runtime_field() {
    python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))[sys.argv[2]])' "$RT_DIR/$1.json" "$2"
}
addon=$(runtime_field generated gpu_addon)
trust=$(runtime_field generated trust_cache)
image=$(runtime_field request os_image)
python3 "$DEVICE/scripts/stage-auth-music-addon.py" --unixnu . --device "$DEVICE" \
    --addon "$addon" --trust "$trust" --os-image "$image" --report "$RT_DIR/auth-music.json"
rm -f "$IPSW"/*.dmg*
df -h "$WORK_ROOT"

kernel=$(find "$DIR/kernel" -name kernel.macho -print | sed -n '1p')
efi="$DIR/package/Build/Out/AARCH64-DEBUG/UniXNU.efi"
darwin="$DIR/tree/build/DarwinBoot/DEBUG_CLANGPDB/AARCH64/DarwinBoot.efi"
vroot="$DIR/tree/build/sheng-source-storage/root-policies.bin"
mkdir -p "$OUT_STAGE"
OUT_DIR="$OUT_STAGE" UNIXNU="$PWD" SOC="$DEVICE/soc/sm8845" \
    UNIXNU_EFI="$efi" DARWINBOOT_EFI="$darwin" UNIXNU_VROOT="$vroot" \
    UNIXNU_DATA_SEED="$SEED" UNIXNU_GPU_ADDON="$addon" UNIXNU_TRUSTCACHE="$trust" \
    UNIXNU_IPSW_DIR="$IPSW" bash "$DEVICE/tools/pack-ipados27-bootimg.sh" "${kernel:?Missing kernel}"
cd "$OUT_STAGE"
cp "$efi" UniXNU-bds.efi
cp "$darwin" DarwinBoot.efi
cp "$vroot" root-policies.bin
cp -c "$SEED" "scratch-data-${DATA_GIB}g.img" || cp "$SEED" "scratch-data-${DATA_GIB}g.img"
cp "$SEED.json" "scratch-data-${DATA_GIB}g.json"
files=(boot-ipados27.img kernel-staged.macho kernel.macho.adt kernel.macho.trustcache
       kernel.macho.gpuaddon root-policies.bin UniXNU-bds.efi DarwinBoot.efi unixnu.toml
       "scratch-data-${DATA_GIB}g.img" "scratch-data-${DATA_GIB}g.json")
shasum -a 256 "${files[@]}" > SHA256SUMS.txt
tar -czf opd2515-ipados27-wave45-kit.tar.gz SHA256SUMS.txt "${files[@]}"
echo "Kit ready: $OUT_STAGE/opd2515-ipados27-wave45-kit.tar.gz"
