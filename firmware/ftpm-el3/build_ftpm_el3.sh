#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="${ROOT:-${SCRIPT_DIR}}"
TPM_ROOT="${TPM_ROOT:-${SCRIPT_DIR}/../third_party/ms-tpm-20-ref/TPMCmd}"
WOLF_ROOT="${WOLF_ROOT:-${SCRIPT_DIR}/../third_party/wolfssl}"
if [ -z "${CROSS_COMPILE+x}" ]; then
    if [ "$(uname -m)" = "aarch64" ] || [ "$(uname -m)" = "arm64" ]; then
        if command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
            CROSS_COMPILE="aarch64-linux-gnu-"
        else
            CROSS_COMPILE=""
        fi
    else
        CROSS_COMPILE="aarch64-linux-gnu-"
    fi
fi
CC="${CROSS_COMPILE}gcc"
AR="${CROSS_COMPILE}ar"

CFLAGS=(
    -Os
    -mgeneral-regs-only
    -mstrict-align
    -mno-outline-atomics
    -fno-stack-protector
    -fno-pic
    -fno-pie
    -U_FORTIFY_SOURCE
    -D_FORTIFY_SOURCE=0
    -ffunction-sections
    -fdata-sections
    -DNDEBUG
    -DWOLFSSL_USER_SETTINGS
    -DWOLFSSL_LIB
    -DHASH_LIB=Wolf
    -DSYM_LIB=Wolf
    -DMATH_LIB=TpmBigNum
    -DBN_MATH_LIB=Wolf
    -I"${ROOT}/wolf_cfg"
    -I"${ROOT}/cfg"
    -I"${WOLF_ROOT}"
    -I"${TPM_ROOT}/Platform/include"
    -I"${TPM_ROOT}/Platform/include/prototypes"
    -I"${TPM_ROOT}/tpm/include"
    -I"${TPM_ROOT}/tpm/include/public"
    -I"${TPM_ROOT}/tpm/include/public/prototypes"
    -I"${TPM_ROOT}/tpm/include/private"
    -I"${TPM_ROOT}/tpm/include/private/prototypes"
    -I"${TPM_ROOT}/tpm/include/platform_interface"
    -I"${TPM_ROOT}/tpm/include/platform_interface/prototypes"
    -I"${TPM_ROOT}/tpm/cryptolibs/common/include"
    -I"${TPM_ROOT}/tpm/cryptolibs/TpmBigNum"
    -I"${TPM_ROOT}/tpm/cryptolibs/TpmBigNum/include"
    -I"${TPM_ROOT}/tpm/cryptolibs/wolf/include"
)

rm -rf "${ROOT}/obj"
mkdir -p "${ROOT}/obj"

echo "[1/4] Compiling wolfCrypt primitives..."
WOLF_SRCS=(
    "${WOLF_ROOT}/wolfcrypt/src/sha.c"
    "${WOLF_ROOT}/wolfcrypt/src/sha256.c"
    "${WOLF_ROOT}/wolfcrypt/src/sha512.c"
    "${WOLF_ROOT}/wolfcrypt/src/aes.c"
    "${WOLF_ROOT}/wolfcrypt/src/tfm.c"
    "${WOLF_ROOT}/wolfcrypt/src/ecc.c"
    "${WOLF_ROOT}/wolfcrypt/src/wolfmath.c"
    "${WOLF_ROOT}/wolfcrypt/src/wc_port.c"
)
for src in "${WOLF_SRCS[@]}"; do
    base=$(basename "${src}" .c)
    "${CC}" "${CFLAGS[@]}" -c "${src}" -o "${ROOT}/obj/wolf_${base}.o"
done

echo "[2/4] Compiling TpmBigNum & Wolf glue..."
for src in "${TPM_ROOT}"/tpm/cryptolibs/TpmBigNum/*.c "${TPM_ROOT}"/tpm/cryptolibs/wolf/*.c; do
    [ -f "${src}" ] || continue
    base=$(basename "${src}" .c)
    "${CC}" "${CFLAGS[@]}" -c "${src}" -o "${ROOT}/obj/bn_${base}.o"
done

echo "[3/4] Compiling Microsoft TPM 2.0 Core..."
while IFS= read -r -d '' src; do
    rel="${src#${TPM_ROOT}/tpm/src/}"
    out="tpm_${rel//\//_}"
    out="${out%.c}.o"
    "${CC}" "${CFLAGS[@]}" -c "${src}" -o "${ROOT}/obj/${out}" &
    if (( $(jobs -r | wc -l) >= 4 )); then
        wait -n
    fi
done < <(find "${TPM_ROOT}/tpm/src" -name "*.c" -print0)
wait

echo "[4/4] Compiling bare-metal RPi5 Platform & archiving libftpm_el3.a..."
"${CC}" "${CFLAGS[@]}" -c "${ROOT}/plat/rpi5_ftpm_platform.c" -o "${ROOT}/obj/plat_rpi5.o"
"${CC}" -mgeneral-regs-only -c "${ROOT}/plat/setjmp_aarch64.S" -o "${ROOT}/obj/setjmp_aarch64.o"

rm -f "${ROOT}/libftpm_el3.a"
"${AR}" rcs "${ROOT}/libftpm_el3.a" "${ROOT}"/obj/*.o
ls -lh "${ROOT}/libftpm_el3.a"
echo "=== Undefined symbols in libftpm_el3.a ==="
if nm -u "${ROOT}/libftpm_el3.a" | grep -E "__(memset|memcpy|memmove|strcpy|snprintf|vsnprintf)_chk" >/dev/null; then
    echo "FATAL: glibc fortify symbols leaked into bare-metal libftpm_el3.a!" >&2
    exit 1
fi
