/*
 * RasPutWin - Bare-Metal ARMv8-A EL3 fTPM 2.0 Platform Backend for Raspberry Pi 5
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#define _PLATFORM_DATA_C_
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define VTPM           0
#define FILE_BACKED_NV 0

#include "Platform.h"
#include <public/TpmAlgorithmDefines.h>
#include <wolfssl/wolfcrypt/aes.h>
#include <wolfssl/wolfcrypt/sha256.h>

extern int  ftpm_setjmp(uint64_t env[14]);
extern void ftpm_longjmp(uint64_t env[14], int val) __attribute__((noreturn));
extern UINT16 CryptHashGetDigestSize(TPM_ALG_ID hashAlg);
extern BOOL g_nvOk;
extern BOOL g_inFailureMode;
extern BOOL g_manufactured;

static uint64_t s_jmpBuf[14];
static int      s_ftpm_initialized = 0;
static int      s_nv_dirty = 0;

#define FTPM_POOL_SLOTS 32
#define FTPM_POOL_SIZE  4096
static uint8_t  s_pool_mem[FTPM_POOL_SLOTS][FTPM_POOL_SIZE] __attribute__((aligned(16)));
static uint8_t  s_pool_used[FTPM_POOL_SLOTS];

void *ftpm_wolf_alloc(size_t sz)
{
    if (sz == 0 || sz > FTPM_POOL_SIZE) {
        return NULL;
    }
    for (size_t i = 0; i < FTPM_POOL_SLOTS; i++) {
        if (!s_pool_used[i]) {
            s_pool_used[i] = 1;
            memset(s_pool_mem[i], 0, sz);
            return s_pool_mem[i];
        }
    }
    return NULL;
}

void ftpm_wolf_free(void *ptr)
{
    if (!ptr) {
        return;
    }
    uintptr_t p = (uintptr_t)ptr;
    uintptr_t base = (uintptr_t)&s_pool_mem[0][0];
    if (p >= base && p < base + sizeof(s_pool_mem)) {
        size_t idx = (p - base) / FTPM_POOL_SIZE;
        if (idx < FTPM_POOL_SLOTS) {
            memset(s_pool_mem[idx], 0, FTPM_POOL_SIZE);
            s_pool_used[idx] = 0;
        }
    }
}

void *ftpm_wolf_realloc(void *ptr, size_t sz)
{
    if (!ptr) {
        return ftpm_wolf_alloc(sz);
    }
    if (sz == 0) {
        ftpm_wolf_free(ptr);
        return NULL;
    }
    if (sz <= FTPM_POOL_SIZE) {
        return ptr;
    }
    return NULL;
}

#define BCM2712_RNG200_BASE             0x107d208000ULL
#define RNG_CTRL                        0x00U
#define RNG_BIT_COUNT_THRESHOLD         0x10U
#define RNG_INT_ENABLE                  0x1cU
#define RNG_FIFO_DATA                   0x20U
#define RNG_FIFO_COUNT                  0x24U

static uint64_t s_fallback_prng = 0x5261735075745769ULL;
static uint64_t s_board_seed    = 0;

static inline uint64_t read_cnt(void)
{
    uint64_t v = 0;
#ifdef FTPM_USERSPACE_TEST
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
#else
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
#endif
    return v;
}

static inline uint64_t read_cntfrq(void)
{
    uint64_t f = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f ? f : 54000000ULL;
}

static uint32_t hw_rng32(void)
{
#ifdef FTPM_USERSPACE_TEST
    s_fallback_prng ^= read_cnt() + 0x9e3779b97f4a7c15ULL;
    s_fallback_prng = (s_fallback_prng ^ (s_fallback_prng >> 30)) * 0xbf58476d1ce4e5b9ULL;
    s_fallback_prng = (s_fallback_prng ^ (s_fallback_prng >> 27)) * 0x94d049bb133111ebULL;
    return (uint32_t)(s_fallback_prng ^ (s_fallback_prng >> 31));
#else
    volatile uint32_t *rng = (volatile uint32_t *)(uintptr_t)BCM2712_RNG200_BASE;
    if ((rng[RNG_CTRL / 4] & 0x1fffU) == 0U) {
        rng[RNG_INT_ENABLE / 4] = 0U;
        rng[RNG_BIT_COUNT_THRESHOLD / 4] = 0x40000U;
        rng[RNG_CTRL / 4] = 1U;
    }
    for (uint32_t tries = 0; tries < 4096U; tries++) {
        if ((rng[RNG_FIFO_COUNT / 4] & 0xffU) != 0U) {
            return rng[RNG_FIFO_DATA / 4] ^ (uint32_t)s_board_seed;
        }
    }
    s_fallback_prng ^= read_cnt() ^ s_board_seed ^ 0x9e3779b97f4a7c15ULL;
    s_fallback_prng = (s_fallback_prng ^ (s_fallback_prng >> 30)) * 0xbf58476d1ce4e5b9ULL;
    return (uint32_t)(s_fallback_prng ^ (s_fallback_prng >> 31));
#endif
}

int ftpm_wolf_rng_block(unsigned char *out, unsigned int sz)
{
    unsigned int off = 0;
    while (off < sz) {
        uint32_t w = hw_rng32();
        unsigned int chunk = (sz - off < 4U) ? (sz - off) : 4U;
        memcpy(out + off, &w, chunk);
        off += chunk;
    }
    return 0;
}

int wc_RNG_GenerateBlock(WC_RNG *rng, byte *output, word32 sz)
{
    (void)rng;
    return ftpm_wolf_rng_block(output, sz);
}

LIB_EXPORT int32_t _plat__GetEntropy(unsigned char *entropy, uint32_t amount)
{
    if (amount == 0) {
        lastEntropy = hw_rng32();
        return 0;
    }
    uint32_t off = 0;
    while (off < amount) {
        uint32_t rnd = hw_rng32();
        if (rnd == lastEntropy) {
            rnd ^= (uint32_t)read_cnt() | 1U;
        }
        lastEntropy = rnd;
        uint32_t chunk = (amount - off < 4U) ? (amount - off) : 4U;
        memcpy(entropy + off, &rnd, chunk);
        off += chunk;
    }
    return (int32_t)amount;
}

LIB_EXPORT int  _plat__IsCanceled(void)  { return s_isCanceled; }
LIB_EXPORT void _plat__SetCancel(void)   { s_isCanceled = TRUE; }
LIB_EXPORT void _plat__ClearCancel(void) { s_isCanceled = FALSE; }

LIB_EXPORT unsigned char _plat__LocalityGet(void) { return s_locality; }
LIB_EXPORT void _plat__LocalitySet(unsigned char locality)
{
    if (locality > 4 && locality < 32) {
        locality = 0;
    }
    s_locality = locality;
}
LIB_EXPORT int  _plat__PhysicalPresenceAsserted(void)   { return s_physicalPresence; }
LIB_EXPORT void _plat__Signal_PhysicalPresenceOn(void)  { s_physicalPresence = TRUE; }
LIB_EXPORT void _plat__Signal_PhysicalPresenceOff(void) { s_physicalPresence = FALSE; }

#define CLOCK_NOMINAL       30000U
#define CLOCK_ADJUST_COARSE 300U
#define CLOCK_ADJUST_MEDIUM 30U
#define CLOCK_ADJUST_FINE   1U
#define CLOCK_ADJUST_LIMIT  5000U

LIB_EXPORT void _plat__TimerReset(void)
{
    s_lastSystemTime = 0;
    s_tpmTime        = 0;
    s_adjustRate     = CLOCK_NOMINAL;
    s_timerReset     = TRUE;
    s_timerStopped   = TRUE;
}

LIB_EXPORT void _plat__TimerRestart(void)
{
    s_timerStopped = TRUE;
}

LIB_EXPORT uint64_t _plat__RealTime(void)
{
    uint64_t ticks = read_cnt();
    uint64_t freq  = read_cntfrq();
    return (ticks / (freq / 1000ULL));
}

LIB_EXPORT uint64_t _plat__TimerRead(void)
{
    uint64_t timeNow = _plat__RealTime();
    if (s_lastSystemTime == 0) {
        s_lastSystemTime   = timeNow;
        s_lastReportedTime = 0;
        s_realTimePrevious = 0;
    }
    if (timeNow < s_lastReportedTime) {
        s_lastSystemTime = timeNow;
    }
    s_lastReportedTime = timeNow;
    uint64_t timeDiff = timeNow - s_lastSystemTime;
    s_lastSystemTime  = timeNow;
    uint64_t adjusted = (timeDiff * CLOCK_NOMINAL) / (s_adjustRate ? s_adjustRate : CLOCK_NOMINAL);
    s_tpmTime += adjusted;
    return s_tpmTime;
}

LIB_EXPORT int _plat__TimerWasReset(void)
{
    int ret = s_timerReset;
    s_timerReset = FALSE;
    return ret;
}

LIB_EXPORT int _plat__TimerWasStopped(void)
{
    int ret = s_timerStopped;
    s_timerStopped = FALSE;
    return ret;
}

LIB_EXPORT void _plat__ClockRateAdjust(_plat__ClockAdjustStep adjust)
{
    switch (adjust) {
    case PLAT_TPM_CLOCK_ADJUST_COARSE_SLOWER: s_adjustRate += CLOCK_ADJUST_COARSE; break;
    case PLAT_TPM_CLOCK_ADJUST_MEDIUM_SLOWER: s_adjustRate += CLOCK_ADJUST_MEDIUM; break;
    case PLAT_TPM_CLOCK_ADJUST_FINE_SLOWER:   s_adjustRate += CLOCK_ADJUST_FINE;   break;
    case PLAT_TPM_CLOCK_ADJUST_FINE_FASTER:   s_adjustRate -= CLOCK_ADJUST_FINE;   break;
    case PLAT_TPM_CLOCK_ADJUST_MEDIUM_FASTER: s_adjustRate -= CLOCK_ADJUST_MEDIUM; break;
    case PLAT_TPM_CLOCK_ADJUST_COARSE_FASTER: s_adjustRate -= CLOCK_ADJUST_COARSE; break;
    }
    if (s_adjustRate > (CLOCK_NOMINAL + CLOCK_ADJUST_LIMIT)) s_adjustRate = CLOCK_NOMINAL + CLOCK_ADJUST_LIMIT;
    if (s_adjustRate < (CLOCK_NOMINAL - CLOCK_ADJUST_LIMIT)) s_adjustRate = CLOCK_NOMINAL - CLOCK_ADJUST_LIMIT;
}

LIB_EXPORT int _plat__Signal_PowerOn(void)
{
    _plat__TimerReset();
    s_powerLost = TRUE;
    return 0;
}

LIB_EXPORT int _plat__WasPowerLost(void)
{
    int ret = s_powerLost;
    s_powerLost = FALSE;
    return ret;
}

LIB_EXPORT int _plat__Signal_Reset(void)
{
    _plat__TimerRestart();
    _TPM_Init();
    return 0;
}

LIB_EXPORT void _plat__Signal_PowerOff(void)
{
    s_NvIsAvailable = FALSE;
}

LIB_EXPORT void _plat__NvErrors(int recoverable, int unrecoverable)
{
    s_NV_recoverable   = recoverable;
    s_NV_unrecoverable = unrecoverable;
}

LIB_EXPORT int _plat__NVEnable(void *platParameter, size_t paramSize)
{
    (void)platParameter;
    (void)paramSize;
    s_NV_unrecoverable = FALSE;
    s_NV_recoverable   = FALSE;
    s_NvIsAvailable    = TRUE;
    return 0;
}

LIB_EXPORT void _plat__NVDisable(void *platParameter, size_t paramSize)
{
    (void)platParameter;
    (void)paramSize;
    s_NvIsAvailable = FALSE;
}

LIB_EXPORT int _plat__GetNvReadyState(void)
{
    return s_NvIsAvailable ? NV_READY : NV_WRITEFAILURE;
}

LIB_EXPORT int _plat__NvMemoryRead(unsigned int startOffset, unsigned int size, void *data)
{
    if (startOffset + size <= NV_MEMORY_SIZE) {
        memcpy(data, &s_NV[startOffset], size);
        return TRUE;
    }
    return FALSE;
}

LIB_EXPORT int _plat__NvGetChangedStatus(unsigned int startOffset, unsigned int size, void *data)
{
    if (startOffset + size <= NV_MEMORY_SIZE) {
        return (memcmp(&s_NV[startOffset], data, size) != 0) ? NV_HAS_CHANGED : NV_IS_SAME;
    }
    return NV_INVALID_LOCATION;
}

LIB_EXPORT int _plat__NvMemoryWrite(unsigned int startOffset, unsigned int size, void *data)
{
    if (startOffset + size <= NV_MEMORY_SIZE) {
        memcpy(&s_NV[startOffset], data, size);
        s_nv_dirty = 1;
        return TRUE;
    }
    return FALSE;
}

LIB_EXPORT int _plat__NvMemoryClear(unsigned int startOffset, unsigned int size)
{
    if (startOffset + size <= NV_MEMORY_SIZE) {
        memset(&s_NV[startOffset], 0xff, size);
        s_nv_dirty = 1;
        return TRUE;
    }
    return FALSE;
}

LIB_EXPORT int _plat__NvMemoryMove(unsigned int sourceOffset, unsigned int destOffset, unsigned int size)
{
    if (sourceOffset + size <= NV_MEMORY_SIZE && destOffset + size <= NV_MEMORY_SIZE) {
        if (sourceOffset > destOffset) {
            for (unsigned int i = 0; i < size; i++) {
                s_NV[destOffset + i] = s_NV[sourceOffset + i];
            }
        } else if (destOffset > sourceOffset) {
            for (unsigned int i = size; i > 0; i--) {
                s_NV[destOffset + i - 1] = s_NV[sourceOffset + i - 1];
            }
        }
        s_nv_dirty = 1;
        return TRUE;
    }
    return FALSE;
}

LIB_EXPORT int  _plat__NvCommit(void)           { return 0; }
LIB_EXPORT void _plat__TearDown(void)           { memset(s_NV, 0xff, NV_MEMORY_SIZE); }
LIB_EXPORT void _plat__SetNvAvail(void)         { s_NvIsAvailable = TRUE; }
LIB_EXPORT void _plat__ClearNvAvail(void)       { s_NvIsAvailable = FALSE; }
LIB_EXPORT int  _plat__NVNeedsManufacture(void) { return FALSE; }

LIB_EXPORT int      _plat__ACT_GetImplemented(uint32_t act) { (void)act; return FALSE; }
LIB_EXPORT uint32_t _plat__ACT_GetRemaining(uint32_t act)   { (void)act; return 0; }
LIB_EXPORT int      _plat__ACT_GetSignaled(uint32_t act)    { (void)act; return FALSE; }
LIB_EXPORT void     _plat__ACT_SetSignaled(uint32_t act, int on) { (void)act; (void)on; }
LIB_EXPORT int      _plat__ACT_UpdateCounter(uint32_t act, uint32_t newValue) { (void)act; (void)newValue; return FALSE; }
LIB_EXPORT void     _plat__ACT_EnableTicks(int enable)      { (void)enable; }
LIB_EXPORT int      _plat__ACT_Initialize(void)             { return 0; }

LIB_EXPORT void _plat__GetPlatformManufactureData(uint8_t *pPlatformPersistentData, uint32_t bufferSize)
{
    if (bufferSize != 0) {
        memset(pPlatformPersistentData, 0xff, bufferSize);
    }
}

static uint32_t fourcc_be(const char s[4])
{
    const uint8_t *b = (const uint8_t *)s;
    return (((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | (uint32_t)b[3]);
}

LIB_EXPORT uint32_t _plat__GetManufacturerCapabilityCode(void) { return fourcc_be("MSFT"); }
LIB_EXPORT uint32_t _plat__GetVendorCapabilityCode(int index)
{
    switch (index) {
    case 1: return fourcc_be("RPi5");
    case 2: return fourcc_be("RasP");
    case 3: return fourcc_be("utWi");
    case 4: return fourcc_be("nTPM");
    default: return 0;
    }
}
LIB_EXPORT uint32_t _plat__GetTpmFirmwareVersionHigh(void) { return 0x20261218U; }
LIB_EXPORT uint32_t _plat__GetTpmFirmwareVersionLow(void)  { return 0x00050000U; }
LIB_EXPORT uint16_t _plat__GetTpmFirmwareSvn(void)         { return 1; }
LIB_EXPORT uint16_t _plat__GetTpmFirmwareMaxSvn(void)      { return 255; }
LIB_EXPORT uint32_t _plat__GetTpmType(void)                { return 1; }

static const PCR_Attributes s_initAttributes[IMPLEMENTATION_PCR] = {
    {1, 0, 0, 0, 0,    0x1F}, {1, 0, 0, 0, 0,    0x1F}, {1, 0, 0, 0, 0,    0x1F}, {1, 0, 0, 0, 0,    0x1F},
    {1, 0, 0, 0, 0,    0x1F}, {1, 0, 0, 0, 0,    0x1F}, {1, 0, 0, 0, 0,    0x1F}, {1, 0, 0, 0, 0,    0x1F},
    {1, 0, 0, 0, 0,    0x1F}, {1, 0, 0, 0, 0,    0x1F}, {1, 0, 0, 0, 0,    0x1F}, {1, 0, 0, 0, 0,    0x1F},
    {1, 0, 0, 0, 0,    0x1F}, {1, 0, 0, 0, 0,    0x1F}, {1, 0, 0, 0, 0,    0x1F}, {1, 0, 0, 0, 0,    0x1F},
    {0, 0, 0, 0, 0x0F, 0x1F}, {0, 0, 0, 0, 0x10, 0x1C}, {0, 0, 0, 0, 0x10, 0x1C}, {0, 0, 0, 0, 0x10, 0x0C},
    {0, 1, 1, 1, 0x14, 0x0E}, {0, 1, 1, 1, 0x14, 0x04}, {0, 1, 1, 1, 0x14, 0x04}, {0, 0, 0, 0, 0x0F, 0x1F},
};

UINT32 _platPcr__NumberOfPcrs(void)
{
    return IMPLEMENTATION_PCR;
}

PCR_Attributes _platPcr__GetPcrInitializationAttributes(UINT32 pcrNumber)
{
    if (pcrNumber >= IMPLEMENTATION_PCR) {
        pcrNumber = 0;
    }
    return s_initAttributes[pcrNumber];
}

BOOL _platPcr_IsPcrBankDefaultActive(TPM_ALG_ID pcrAlg)
{
    return (pcrAlg == TPM_ALG_SHA256) ? TRUE : FALSE;
}

TPM_RC _platPcr__GetInitialValueForPcr(
    UINT32     pcrNumber,
    TPM_ALG_ID pcrAlg,
    BYTE       startupLocality,
    BYTE      *pcrData,
    uint16_t   bufferSize,
    uint16_t  *pcrLength)
{
    uint16_t pcrSize = CryptHashGetDigestSize(pcrAlg);
    *pcrLength = 0;
    if (pcrNumber >= IMPLEMENTATION_PCR || pcrSize == 0 || bufferSize < pcrSize) {
        return TPM_RC_FAILURE;
    }
    PCR_Attributes attrs = _platPcr__GetPcrInitializationAttributes(pcrNumber);
    BYTE defaultVal = ((attrs.resetLocality & 0x10) != 0) ? 0xFF : 0x00;
    if (pcrNumber == HCRTM_PCR && startupLocality == 4) {
        defaultVal = startupLocality;
    }
    memset(pcrData, defaultVal, pcrSize);
    *pcrLength = pcrSize;
    return TPM_RC_SUCCESS;
}

LIB_EXPORT NORETURN void _plat__Fail(void)
{
    ftpm_longjmp(s_jmpBuf, 1);
}

LIB_EXPORT void _plat__RunCommand(
    uint32_t        requestSize,
    unsigned char  *request,
    uint32_t       *responseSize,
    unsigned char **response)
{
    ftpm_setjmp(s_jmpBuf);
    ExecuteCommand(requestSize, request, responseSize, response);
}

void rpi5_ftpm_init(uint64_t board_seed)
{
    if (s_ftpm_initialized) {
        return;
    }
    s_board_seed       = board_seed;
    s_isCanceled       = FALSE;
    s_locality         = 0;
    s_physicalPresence = TRUE;

    memset(s_NV, 0xff, NV_MEMORY_SIZE);
    _plat__NVEnable(NULL, 0);
    _plat__Signal_PowerOn();
    TPM_Manufacture(1);
    _plat__SetNvAvail();
    _TPM_Init();
    s_ftpm_initialized = 1;
    s_nv_dirty = 1;
}

int rpi5_ftpm_load_nv(const void *nv_blob, uint32_t nv_size)
{
    if (!nv_blob || nv_size != NV_MEMORY_SIZE) {
        return -1;
    }
    memcpy(s_NV, nv_blob, NV_MEMORY_SIZE);
    _plat__NVEnable(NULL, 0);
    _plat__SetNvAvail();
    _plat__Signal_PowerOn();
    _TPM_Init();
    if (!g_nvOk || g_inFailureMode) {
        memset(s_NV, 0xff, NV_MEMORY_SIZE);
        TPM_Manufacture(1);
        _TPM_Init();
    } else {
        g_manufactured = TRUE;
    }
    s_ftpm_initialized = 1;
    s_nv_dirty = 0;
    return 0;
}

int rpi5_ftpm_save_nv(void *nv_out, uint32_t nv_size, int *was_dirty)
{
    if (!nv_out || nv_size < NV_MEMORY_SIZE) {
        return -1;
    }
    if (was_dirty) {
        *was_dirty = s_nv_dirty;
    }
    memcpy(nv_out, s_NV, NV_MEMORY_SIZE);
    s_nv_dirty = 0;
    return 0;
}

void rpi5_ftpm_exec(uint8_t locality, uint8_t *cmd_buf, uint32_t cmd_len, uint32_t max_resp_len, uint32_t *out_resp_len)
{
    if (!s_ftpm_initialized) {
        rpi5_ftpm_init(0);
    }
    _plat__LocalitySet(locality);
    _plat__ClearCancel();
    unsigned char *resp_ptr = cmd_buf;
    uint32_t resp_size = max_resp_len;
    _plat__RunCommand(cmd_len, cmd_buf, &resp_size, &resp_ptr);
    if (resp_ptr != cmd_buf && resp_size <= max_resp_len) {
        memcpy(cmd_buf, resp_ptr, resp_size);
    }
    if (out_resp_len) {
        *out_resp_len = resp_size;
    }
}

#define RPI5_FTPM_SLOT_MAGIC   0x314D505446575052ULL /* "RPWFTPM1" */
#define RPI5_FTPM_SLOT_VERSION 2U
#define RPI5_FTPM_SLOT_SIZE    (4096U + NV_MEMORY_SIZE) /* 20480 bytes */

typedef struct __attribute__((packed)) {
    uint64_t magic;
    uint32_t version;
    uint32_t payload_size;
    uint64_t seq;
    uint8_t  salt[16];
    uint8_t  iv[16];
    uint8_t  hmac[32];
    uint8_t  pad[4096 - 88];
} rpi5_ftpm_nv_hdr_t;

static void secure_zero(volatile void *ptr, size_t len)
{
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    while (len-- > 0) {
        *p++ = 0;
    }
}

static int derive_slot_keys(
    uint64_t       board_serial,
    const uint8_t  salt[16],
    uint8_t        enc_key[32],
    uint8_t        mac_key[32])
{
    static const uint8_t enc_label[15] = "RPW-FTPM-ENC-V1";
    static const uint8_t mac_label[15] = "RPW-FTPM-MAC-V1";
    uint8_t serial_le[8];
    wc_Sha256 sha;

    for (unsigned int i = 0; i < 8U; i++) {
        serial_le[i] = (uint8_t)((board_serial >> (i * 8U)) & 0xFFU);
    }

    if (wc_InitSha256(&sha) != 0) {
        return -1;
    }
    if (wc_Sha256Update(&sha, enc_label, sizeof(enc_label)) != 0 ||
        wc_Sha256Update(&sha, serial_le, sizeof(serial_le)) != 0 ||
        wc_Sha256Update(&sha, salt, 16) != 0 ||
        wc_Sha256Final(&sha, enc_key) != 0) {
        wc_Sha256Free(&sha);
        return -1;
    }
    wc_Sha256Free(&sha);

    if (wc_InitSha256(&sha) != 0) {
        return -1;
    }
    if (wc_Sha256Update(&sha, mac_label, sizeof(mac_label)) != 0 ||
        wc_Sha256Update(&sha, serial_le, sizeof(serial_le)) != 0 ||
        wc_Sha256Update(&sha, salt, 16) != 0 ||
        wc_Sha256Final(&sha, mac_key) != 0) {
        wc_Sha256Free(&sha);
        return -1;
    }
    wc_Sha256Free(&sha);
    return 0;
}

static int compute_slot_hmac(
    const uint8_t  mac_key[32],
    const uint8_t *hdr_prefix_56,
    const uint8_t *ciphertext_16k,
    uint8_t        out_mac[32])
{
    uint8_t ipad[64];
    uint8_t opad[64];
    uint8_t inner_hash[32];
    wc_Sha256 sha;

    for (unsigned int i = 0; i < 64U; i++) {
        uint8_t k = (i < 32U) ? mac_key[i] : 0U;
        ipad[i] = (uint8_t)(k ^ 0x36U);
        opad[i] = (uint8_t)(k ^ 0x5CU);
    }

    if (wc_InitSha256(&sha) != 0) {
        secure_zero(ipad, sizeof(ipad));
        secure_zero(opad, sizeof(opad));
        return -1;
    }
    if (wc_Sha256Update(&sha, ipad, sizeof(ipad)) != 0 ||
        wc_Sha256Update(&sha, hdr_prefix_56, 56U) != 0 ||
        wc_Sha256Update(&sha, ciphertext_16k, NV_MEMORY_SIZE) != 0 ||
        wc_Sha256Final(&sha, inner_hash) != 0) {
        wc_Sha256Free(&sha);
        secure_zero(ipad, sizeof(ipad));
        secure_zero(opad, sizeof(opad));
        secure_zero(inner_hash, sizeof(inner_hash));
        return -1;
    }
    wc_Sha256Free(&sha);

    if (wc_InitSha256(&sha) != 0) {
        secure_zero(ipad, sizeof(ipad));
        secure_zero(opad, sizeof(opad));
        secure_zero(inner_hash, sizeof(inner_hash));
        return -1;
    }
    if (wc_Sha256Update(&sha, opad, sizeof(opad)) != 0 ||
        wc_Sha256Update(&sha, inner_hash, sizeof(inner_hash)) != 0 ||
        wc_Sha256Final(&sha, out_mac) != 0) {
        wc_Sha256Free(&sha);
        secure_zero(ipad, sizeof(ipad));
        secure_zero(opad, sizeof(opad));
        secure_zero(inner_hash, sizeof(inner_hash));
        return -1;
    }
    wc_Sha256Free(&sha);

    secure_zero(ipad, sizeof(ipad));
    secure_zero(opad, sizeof(opad));
    secure_zero(inner_hash, sizeof(inner_hash));
    return 0;
}

static int ct_memcmp32(const uint8_t a[32], const uint8_t b[32])
{
    uint8_t diff = 0U;
    for (unsigned int i = 0; i < 32U; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return (diff == 0U) ? 0 : -1;
}

int rpi5_ftpm_is_nv_dirty(void)
{
    return s_nv_dirty ? 1 : 0;
}

void rpi5_ftpm_clear_nv_dirty(void)
{
    s_nv_dirty = 0;
}

void rpi5_ftpm_digest_nv(uint8_t out_sha256[32])
{
    wc_Sha256 sha;
    if (!out_sha256) {
        return;
    }
    memset(out_sha256, 0, 32);
    if (wc_InitSha256(&sha) == 0) {
        wc_Sha256Update(&sha, s_NV, NV_MEMORY_SIZE);
        wc_Sha256Final(&sha, out_sha256);
        wc_Sha256Free(&sha);
    }
}

int rpi5_ftpm_seal_nv(uint64_t board_serial, uint64_t seq, uint8_t out_slot[RPI5_FTPM_SLOT_SIZE])
{
    rpi5_ftpm_nv_hdr_t *hdr;
    uint8_t enc_key[32];
    uint8_t mac_key[32];
    Aes aes;

    if (!out_slot || seq == 0ULL) {
        return -1;
    }

    memset(out_slot, 0xFF, RPI5_FTPM_SLOT_SIZE);
    hdr = (rpi5_ftpm_nv_hdr_t *)out_slot;
    hdr->magic        = RPI5_FTPM_SLOT_MAGIC;
    hdr->version      = RPI5_FTPM_SLOT_VERSION;
    hdr->payload_size = NV_MEMORY_SIZE;
    hdr->seq          = seq;
    ftpm_wolf_rng_block(hdr->salt, sizeof(hdr->salt));
    ftpm_wolf_rng_block(hdr->iv, sizeof(hdr->iv));

    if (derive_slot_keys(board_serial, hdr->salt, enc_key, mac_key) != 0) {
        secure_zero(enc_key, sizeof(enc_key));
        secure_zero(mac_key, sizeof(mac_key));
        return -1;
    }

    if (wc_AesInit(&aes, NULL, INVALID_DEVID) != 0) {
        secure_zero(enc_key, sizeof(enc_key));
        secure_zero(mac_key, sizeof(mac_key));
        return -1;
    }
    if (wc_AesSetKey(&aes, enc_key, 32, hdr->iv, AES_ENCRYPTION) != 0 ||
        wc_AesCtrEncrypt(&aes, out_slot + 4096U, s_NV, NV_MEMORY_SIZE) != 0) {
        wc_AesFree(&aes);
        secure_zero(&aes, sizeof(aes));
        secure_zero(enc_key, sizeof(enc_key));
        secure_zero(mac_key, sizeof(mac_key));
        return -1;
    }
    wc_AesFree(&aes);
    secure_zero(&aes, sizeof(aes));

    if (compute_slot_hmac(mac_key, out_slot, out_slot + 4096U, hdr->hmac) != 0) {
        secure_zero(enc_key, sizeof(enc_key));
        secure_zero(mac_key, sizeof(mac_key));
        return -1;
    }

    secure_zero(enc_key, sizeof(enc_key));
    secure_zero(mac_key, sizeof(mac_key));
    s_nv_dirty = 0;
    return 0;
}

int rpi5_ftpm_verify_slot(uint64_t board_serial, const uint8_t in_slot[RPI5_FTPM_SLOT_SIZE], uint64_t *out_seq)
{
    const rpi5_ftpm_nv_hdr_t *hdr;
    uint8_t enc_key[32];
    uint8_t mac_key[32];
    uint8_t calc_mac[32];
    int rc = -1;

    if (!in_slot) {
        return -1;
    }

    hdr = (const rpi5_ftpm_nv_hdr_t *)in_slot;
    if (hdr->magic != RPI5_FTPM_SLOT_MAGIC ||
        hdr->version != RPI5_FTPM_SLOT_VERSION ||
        hdr->payload_size != NV_MEMORY_SIZE ||
        hdr->seq == 0ULL) {
        return -1;
    }

    if (derive_slot_keys(board_serial, hdr->salt, enc_key, mac_key) != 0) {
        goto cleanup;
    }
    if (compute_slot_hmac(mac_key, in_slot, in_slot + 4096U, calc_mac) != 0) {
        goto cleanup;
    }
    if (ct_memcmp32(calc_mac, hdr->hmac) != 0) {
        goto cleanup;
    }

    if (out_seq) {
        *out_seq = hdr->seq;
    }
    rc = 0;

cleanup:
    secure_zero(enc_key, sizeof(enc_key));
    secure_zero(mac_key, sizeof(mac_key));
    secure_zero(calc_mac, sizeof(calc_mac));
    return rc;
}

int rpi5_ftpm_unseal_and_load(uint64_t board_serial, const uint8_t in_slot[RPI5_FTPM_SLOT_SIZE])
{
    const rpi5_ftpm_nv_hdr_t *hdr;
    uint8_t enc_key[32];
    uint8_t mac_key[32];
    uint8_t calc_mac[32];
    uint8_t dec_iv[16];
    Aes aes;
    int rc = -1;

    if (!in_slot) {
        return -1;
    }

    hdr = (const rpi5_ftpm_nv_hdr_t *)in_slot;
    if (hdr->magic != RPI5_FTPM_SLOT_MAGIC ||
        hdr->version != RPI5_FTPM_SLOT_VERSION ||
        hdr->payload_size != NV_MEMORY_SIZE ||
        hdr->seq == 0ULL) {
        return -1;
    }

    if (derive_slot_keys(board_serial, hdr->salt, enc_key, mac_key) != 0) {
        goto cleanup_keys;
    }
    if (compute_slot_hmac(mac_key, in_slot, in_slot + 4096U, calc_mac) != 0) {
        goto cleanup_keys;
    }
    if (ct_memcmp32(calc_mac, hdr->hmac) != 0) {
        goto cleanup_keys;
    }

    memcpy(dec_iv, hdr->iv, sizeof(dec_iv));
    if (wc_AesInit(&aes, NULL, INVALID_DEVID) != 0) {
        goto cleanup_keys;
    }
    if (wc_AesSetKey(&aes, enc_key, 32, dec_iv, AES_ENCRYPTION) != 0 ||
        wc_AesCtrEncrypt(&aes, s_NV, in_slot + 4096U, NV_MEMORY_SIZE) != 0) {
        wc_AesFree(&aes);
        secure_zero(&aes, sizeof(aes));
        memset(s_NV, 0xFF, NV_MEMORY_SIZE);
        goto cleanup_keys;
    }
    wc_AesFree(&aes);
    secure_zero(&aes, sizeof(aes));

    s_board_seed       = board_serial;
    s_isCanceled       = FALSE;
    s_locality         = 0;
    s_physicalPresence = TRUE;

    _plat__NVEnable(NULL, 0);
    _plat__SetNvAvail();
    _plat__Signal_PowerOn();
    _TPM_Init();
    if (!g_nvOk || g_inFailureMode) {
        memset(s_NV, 0xff, NV_MEMORY_SIZE);
        TPM_Manufacture(1);
        _TPM_Init();
        s_ftpm_initialized = 1;
        s_nv_dirty = 1;
    } else {
        g_manufactured = TRUE;
        s_ftpm_initialized = 1;
        s_nv_dirty = 0;
    }
    rc = 0;

cleanup_keys:
    secure_zero(enc_key, sizeof(enc_key));
    secure_zero(mac_key, sizeof(mac_key));
    secure_zero(calc_mac, sizeof(calc_mac));
    secure_zero(dec_iv, sizeof(dec_iv));
    return rc;
}

void rpi5_ftpm_factory_reset(uint64_t board_seed)
{
    s_ftpm_initialized = 0;
    rpi5_ftpm_init(board_seed);
}
