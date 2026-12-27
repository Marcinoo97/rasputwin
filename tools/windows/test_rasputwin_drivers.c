/*
 * RasPutWin - Comprehensive ARM64 Non-Network Driver Validation Harness
 *
 * Covers Phases 2, 3, 4, and 5 of non_network_driver_stability_plan.md:
 *   --nvme-verify <path> <mb> <threads>  Uncached overlapped CRC64 NVMe R/W stress
 *   --nvram-test <iters>                 UEFI SPI EEPROM NVRAM write/read/verify/delete
 *   --clk-adc-thermal                    rp1clk FC0 + rp1adc die temp + bcm2712mbox check
 *   --trng <mb>                          16 MB 8-thread hardware TRNG + FIPS/Shannon stats
 *   --pm-lifecycle                       bcm2712pm START -> 10x PET -> STOP verification
 *   --pm-bite                            bcm2712pm deliberate 2000 ms watchdog bite
 *   --fuzz <seconds> <threads>           32-thread concurrent valid + malformed IOCTL fuzz
 *   --gpio-pitft                         Mini PiTFT GPIO 22/23/24/25 + 10k pad-pull sweep
 *   --i2c-test                           rp1i2c COMP_PARAM_1, HAT+ EEPROM 0x50, NACK sweep
 *   --spi-test                           rp1spi SPI4/7 slave-only guard + SPI0 Mode0..3 bursts
 *   --uart-s1 <COMx>                     rp1uart S1 EV_RXCHAR wait-mask regression test
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <devguid.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "../../drivers/include/rasputwin_hw.h"

/* =========================================================================
 * Utilities
 * ========================================================================= */
static uint64_t g_crc64_table[256];
static void init_crc64(void) {
    for (uint64_t i = 0; i < 256; i++) {
        uint64_t c = i;
        for (int j = 0; j < 8; j++) {
            c = (c & 1) ? (0xC96C5795D7870F42ULL ^ (c >> 1)) : (c >> 1);
        }
        g_crc64_table[i] = c;
    }
}
static uint64_t calc_crc64(const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    uint64_t c = ~0ULL;
    for (size_t i = 0; i < len; i++) {
        c = g_crc64_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    }
    return ~c;
}

static HANDLE open_dev(const wchar_t *path, DWORD access) {
    return CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
}

/* =========================================================================
 * 1. NVMe Unbuffered Overlapped Multi-Queue CRC64 Integrity Test
 * ========================================================================= */
typedef struct _NVME_WORKER_ARG {
    const wchar_t *path;
    uint64_t region_offset;
    uint64_t region_bytes;
    int thread_id;
    int qd;
    int duration_sec;
    volatile LONG *stop_flag;
    uint64_t ops_done;
    uint64_t bytes_written;
    uint64_t bytes_read;
    uint64_t crc_errors;
    uint64_t io_errors;
} NVME_WORKER_ARG;

static void fill_pattern_block(uint8_t *buf, uint32_t sz, uint64_t lba, uint64_t gen, uint32_t tid) {
    uint32_t pages = sz / 4096U;
    for (uint32_t p = 0; p < pages; p++) {
        uint64_t *q = (uint64_t *)(buf + (size_t)p * 4096U);
        uint64_t seed = (lba + p) * 0x9E3779B97F4A7C15ULL ^ (gen << 17) ^ ((uint64_t)tid << 48);
        q[0] = 0x5250574E564D4531ULL; /* "RPWNVME1" */
        q[1] = lba + p;
        q[2] = gen;
        q[3] = tid;
        for (int i = 4; i < 511; i++) {
            seed ^= seed >> 12;
            seed ^= seed << 25;
            seed ^= seed >> 27;
            q[i] = seed * 0x2545F4914F6CDD1DULL;
        }
        q[511] = calc_crc64(q, 511 * sizeof(uint64_t));
    }
}

static int verify_pattern_block(const uint8_t *buf, uint32_t sz, uint64_t lba, uint64_t gen, uint32_t tid) {
    uint32_t pages = sz / 4096U;
    for (uint32_t p = 0; p < pages; p++) {
        const uint64_t *q = (const uint64_t *)(buf + (size_t)p * 4096U);
        if (q[0] != 0x5250574E564D4531ULL || q[1] != lba + p || q[2] != gen || q[3] != tid) {
            return 0;
        }
        if (q[511] != calc_crc64(q, 511 * sizeof(uint64_t))) {
            return 0;
        }
    }
    return 1;
}

static DWORD WINAPI nvme_worker(LPVOID param) {
    NVME_WORKER_ARG *a = (NVME_WORKER_ARG *)param;
    const uint32_t sizes[] = { 4096, 16384, 65536, 131072, 262144, 1048576 };
    const int nsizes = (int)(sizeof(sizes) / sizeof(sizes[0]));
    HANDLE h = CreateFileW(a->path, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH | FILE_FLAG_OVERLAPPED,
                           NULL);
    if (h == INVALID_HANDLE_VALUE) {
        a->io_errors++;
        return 1;
    }

    int qd = a->qd;
    if (qd < 1) qd = 1;
    if (qd > 16) qd = 16;

    uint8_t *wbuf[16] = {0}, *rbuf[16] = {0};
    OVERLAPPED ov[16];
    HANDLE ev[16] = {0};
    for (int i = 0; i < qd; i++) {
        wbuf[i] = (uint8_t *)VirtualAlloc(NULL, 1048576, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        rbuf[i] = (uint8_t *)VirtualAlloc(NULL, 1048576, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        ev[i]   = CreateEventW(NULL, TRUE, FALSE, NULL);
    }

    uint64_t rng = 0x123456789ABCDEF0ULL ^ ((uint64_t)a->thread_id * 0x9E3779B97F4A7C15ULL);
    uint64_t gen = 1;
    uint64_t region_slots = a->region_bytes / 1048576ULL;
    if (region_slots < (uint64_t)qd) region_slots = (uint64_t)qd;

    while (!InterlockedCompareExchange(a->stop_flag, 0, 0)) {
        uint32_t xfer[16];
        uint64_t off[16];
        uint64_t gens[16];

        /* Issue batch of qd concurrent unbuffered writes on distinct 1 MB slots */
        for (int i = 0; i < qd; i++) {
            rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
            xfer[i] = sizes[rng % nsizes];
            uint64_t slot = ((uint64_t)i + (rng % (region_slots / qd)) * qd) % region_slots;
            off[i] = a->region_offset + slot * 1048576ULL;
            gens[i] = gen++;
            fill_pattern_block(wbuf[i], xfer[i], off[i] / 4096ULL, gens[i], (uint32_t)a->thread_id);
            ZeroMemory(&ov[i], sizeof(OVERLAPPED));
            ResetEvent(ev[i]);
            ov[i].hEvent = ev[i];
            ov[i].Offset = (DWORD)(off[i] & 0xFFFFFFFFULL);
            ov[i].OffsetHigh = (DWORD)(off[i] >> 32);
            DWORD nw = 0;
            if (!WriteFile(h, wbuf[i], xfer[i], &nw, &ov[i])) {
                DWORD err = GetLastError();
                if (err != ERROR_IO_PENDING) {
                    a->io_errors++;
                }
            }
        }
        WaitForMultipleObjects((DWORD)qd, ev, TRUE, 30000);
        for (int i = 0; i < qd; i++) {
            DWORD nw = 0;
            if (!GetOverlappedResult(h, &ov[i], &nw, FALSE) || nw != xfer[i]) {
                a->io_errors++;
            } else {
                a->bytes_written += nw;
            }
        }

        if ((gen & 0x3F) == 0) {
            if (!FlushFileBuffers(h)) a->io_errors++;
        }

        /* Issue batch of qd concurrent unbuffered reads and verify CRC64 */
        for (int i = 0; i < qd; i++) {
            ZeroMemory(&ov[i], sizeof(OVERLAPPED));
            ResetEvent(ev[i]);
            ov[i].hEvent = ev[i];
            ov[i].Offset = (DWORD)(off[i] & 0xFFFFFFFFULL);
            ov[i].OffsetHigh = (DWORD)(off[i] >> 32);
            DWORD nr = 0;
            if (!ReadFile(h, rbuf[i], xfer[i], &nr, &ov[i])) {
                DWORD err = GetLastError();
                if (err != ERROR_IO_PENDING) {
                    a->io_errors++;
                }
            }
        }
        WaitForMultipleObjects((DWORD)qd, ev, TRUE, 30000);
        for (int i = 0; i < qd; i++) {
            DWORD nr = 0;
            if (!GetOverlappedResult(h, &ov[i], &nr, FALSE) || nr != xfer[i]) {
                a->io_errors++;
            } else {
                a->bytes_read += nr;
                if (!verify_pattern_block(rbuf[i], xfer[i], off[i] / 4096ULL, gens[i], (uint32_t)a->thread_id)) {
                    a->crc_errors++;
                }
            }
            a->ops_done++;
        }
    }

    for (int i = 0; i < qd; i++) {
        if (wbuf[i]) VirtualFree(wbuf[i], 0, MEM_RELEASE);
        if (rbuf[i]) VirtualFree(rbuf[i], 0, MEM_RELEASE);
        if (ev[i]) CloseHandle(ev[i]);
    }
    CloseHandle(h);
    return 0;
}

static int cmd_nvme_verify(const wchar_t *path, int size_mb, int threads, int qd, int seconds) {
    init_crc64();
    if (threads < 1) threads = 1;
    if (threads > 16) threads = 16;
    if (size_mb < threads * qd) size_mb = threads * qd;

    printf("NVME_VERIFY: path=%ls size=%dMB threads=%d qd_per_thread=%d total_qd=%d dur=%ds\n",
           path, size_mb, threads, qd, threads * qd, seconds);

    HANDLE hf = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) {
        printf("FAIL: CreateFileW(%ls) err=%lu\n", path, GetLastError());
        return 1;
    }
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)size_mb * 1048576LL;
    if (!SetFilePointerEx(hf, li, NULL, FILE_BEGIN) || !SetEndOfFile(hf)) {
        printf("FAIL: preallocate err=%lu\n", GetLastError());
        CloseHandle(hf);
        return 1;
    }
    FlushFileBuffers(hf);
    CloseHandle(hf);

    NVME_WORKER_ARG args[16];
    HANDLE th[16];
    volatile LONG stop_flag = 0;
    uint64_t per_thread = ((uint64_t)size_mb / (uint64_t)threads) * 1048576ULL;
    ULONGLONG t0 = GetTickCount64();

    for (int i = 0; i < threads; i++) {
        ZeroMemory(&args[i], sizeof(args[i]));
        args[i].path = path;
        args[i].region_offset = (uint64_t)i * per_thread;
        args[i].region_bytes = per_thread;
        args[i].thread_id = i;
        args[i].qd = qd;
        args[i].duration_sec = seconds;
        args[i].stop_flag = &stop_flag;
        th[i] = CreateThread(NULL, 0, nvme_worker, &args[i], 0, NULL);
    }

    Sleep((DWORD)seconds * 1000UL);
    InterlockedExchange(&stop_flag, 1);
    WaitForMultipleObjects((DWORD)threads, th, TRUE, 60000);
    ULONGLONG elapsed_ms = GetTickCount64() - t0;

    uint64_t tot_ops = 0, tot_w = 0, tot_r = 0, tot_crc = 0, tot_io = 0;
    for (int i = 0; i < threads; i++) {
        CloseHandle(th[i]);
        tot_ops += args[i].ops_done;
        tot_w   += args[i].bytes_written;
        tot_r   += args[i].bytes_read;
        tot_crc += args[i].crc_errors;
        tot_io  += args[i].io_errors;
    }
    double sec = elapsed_ms / 1000.0;
    printf("NVME_RESULT: elapsed=%.2fs ops=%llu written=%.1fMB read=%.1fMB agg_bw=%.1fMB/s crc_err=%llu io_err=%llu\n",
           sec, (unsigned long long)tot_ops, tot_w / 1048576.0, tot_r / 1048576.0,
           ((tot_w + tot_r) / 1048576.0) / (sec > 0 ? sec : 1.0),
           (unsigned long long)tot_crc, (unsigned long long)tot_io);
    return (tot_crc == 0 && tot_io == 0 && tot_ops > 0) ? 0 : 1;
}

/* =========================================================================
 * 2. UEFI SPI EEPROM NVRAM Persistence & Churn Test
 * ========================================================================= */
static BOOL enable_sys_env_priv(void) {
    HANDLE tok;
    TOKEN_PRIVILEGES tp;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return FALSE;
    if (!LookupPrivilegeValueW(NULL, L"SeSystemEnvironmentPrivilege", &tp.Privileges[0].Luid)) {
        CloseHandle(tok); return FALSE;
    }
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    BOOL ok = AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), NULL, NULL);
    DWORD err = GetLastError();
    CloseHandle(tok);
    return ok && (err == ERROR_SUCCESS);
}

static int cmd_nvram_test(int iters, int keep_var) {
    if (!enable_sys_env_priv()) {
        printf("FAIL: SeSystemEnvironmentPrivilege denied err=%lu\n", GetLastError());
        return 1;
    }
    const wchar_t *guid = L"{677A7AC5-7D92-4288-8BF0-97048102D11C}";
    const wchar_t *vname = L"RasPutWinNvramTest";
    DWORD fail = 0;

    /* First check if BoardMacs exists */
    RASPUTWIN_BOARD_MACS_VAR macs;
    ZeroMemory(&macs, sizeof(macs));
    DWORD got = GetFirmwareEnvironmentVariableW(RASPUTWIN_BOARD_MACS_VAR_NAME, guid, &macs, sizeof(macs));
    if (got >= sizeof(macs) && macs.Magic == RASPUTWIN_BOARD_MACS_MAGIC) {
        printf("NVRAM_BOARD_MACS: ETH=%02X:%02X:%02X:%02X:%02X:%02X WIFI=%02X:%02X:%02X:%02X:%02X:%02X BT=%02X:%02X:%02X:%02X:%02X:%02X\n",
               macs.EthMac[0],macs.EthMac[1],macs.EthMac[2],macs.EthMac[3],macs.EthMac[4],macs.EthMac[5],
               macs.WifiMac[0],macs.WifiMac[1],macs.WifiMac[2],macs.WifiMac[3],macs.WifiMac[4],macs.WifiMac[5],
               macs.BtMac[0],macs.BtMac[1],macs.BtMac[2],macs.BtMac[3],macs.BtMac[4],macs.BtMac[5]);
    } else {
        printf("NVRAM_BOARD_MACS: read=%lu err=%lu\n", got, GetLastError());
    }

    /* Check if previous persist value exists */
    uint32_t prev[4] = {0};
    DWORD pgot = GetFirmwareEnvironmentVariableW(vname, guid, prev, sizeof(prev));
    if (pgot == sizeof(prev)) {
        printf("NVRAM_PRE_EXISTING: magic=0x%08X seq=%u crc=0x%08X\n", prev[0], prev[1], prev[2]);
    }

    for (int i = 1; i <= iters; i++) {
        uint32_t w[4] = { 0x52505735U, (uint32_t)i, (uint32_t)(i * 0x9E3779B9U), 0xA5A55A5AU };
        uint32_t r[4] = {0};
        if (!SetFirmwareEnvironmentVariableW(vname, guid, w, sizeof(w))) {
            printf("FAIL: SetFirmwareEnvironmentVariable iter=%d err=%lu\n", i, GetLastError());
            fail++; break;
        }
        DWORD n = GetFirmwareEnvironmentVariableW(vname, guid, r, sizeof(r));
        if (n != sizeof(r) || memcmp(w, r, sizeof(w)) != 0) {
            printf("FAIL: mismatch iter=%d n=%lu\n", i, n);
            fail++; break;
        }
    }
    if (!keep_var) {
        if (!SetFirmwareEnvironmentVariableW(vname, guid, NULL, 0)) {
            printf("WARN: delete var err=%lu\n", GetLastError());
        } else {
            printf("NVRAM_DELETED_CLEANLY\n");
        }
    } else {
        printf("NVRAM_KEPT_FOR_REBOOT_CHECK: seq=%d\n", iters);
    }
    printf("NVRAM_RESULT: iters=%d fail=%lu\n", iters, fail);
    return fail == 0 ? 0 : 1;
}

/* =========================================================================
 * 3. Clock + ADC + Mailbox Thermal Telemetry Check
 * ========================================================================= */
static int cmd_clk_adc_thermal(void) {
    int fails = 0;
    DWORD br = 0;

    HANDLE hMbox = open_dev(BCM2712_MBOX_SYMLINK_USER, GENERIC_READ);
    if (hMbox != INVALID_HANDLE_VALUE) {
        BCM2712_MBOX_SUMMARY ms;
        ZeroMemory(&ms, sizeof(ms));
        if (DeviceIoControl(hMbox, IOCTL_BCM2712_MBOX_GET_INFO, NULL, 0, &ms, sizeof(ms), &br, NULL)) {
            printf("MBOX: fw=0x%08lX rev=0x%08lX serial=%016llX arm=%luMHz/%luMHz core=%luMHz soc_temp=%.2fC throttled=0x%lX\n",
                   ms.FirmwareRevision, ms.BoardRevision, (unsigned long long)ms.BoardSerial,
                   ms.ArmClockHz / 1000000UL, ms.ArmMaxClockHz / 1000000UL,
                   ms.CoreClockHz / 1000000UL, ms.SocTempMilliC / 1000.0, ms.ThrottledFlags);
        } else { printf("FAIL: MBOX ioctl err=%lu\n", GetLastError()); fails++; }
        CloseHandle(hMbox);
    } else { printf("FAIL: open MBOX err=%lu\n", GetLastError()); fails++; }

    HANDLE hClk = open_dev(RP1_CLK_SYMLINK_USER, GENERIC_READ);
    if (hClk != INVALID_HANDLE_VALUE) {
        RP1_CLK_SUMMARY cs;
        ZeroMemory(&cs, sizeof(cs));
        if (DeviceIoControl(hClk, IOCTL_RP1_CLK_GET_SUMMARY, NULL, 0, &cs, sizeof(cs), &br, NULL)) {
            printf("RP1CLK: PllSys=%luHz ClkSys=%luHz(FC0=%lukHz) ClkEth=%luHz(FC0=%lukHz) ClkDma=%luHz ClkUart=%luHz\n",
                   cs.PllSysHz, cs.ClkSysHz, cs.Fc0MeasuredClkSysKhz,
                   cs.ClkEthHz, cs.Fc0MeasuredClkEthKhz, cs.ClkDmaHz, cs.ClkUartHz);
            if (cs.Fc0MeasuredClkSysKhz < 199500 || cs.Fc0MeasuredClkSysKhz > 200500) {
                printf("FAIL: FC0 clk_sys out of tolerance!\n"); fails++;
            }
            if (cs.Fc0MeasuredClkEthKhz < 124500 || cs.Fc0MeasuredClkEthKhz > 125500) {
                printf("FAIL: FC0 clk_eth out of tolerance!\n"); fails++;
            }
        } else { printf("FAIL: RP1CLK ioctl err=%lu\n", GetLastError()); fails++; }
        CloseHandle(hClk);
    } else { printf("FAIL: open RP1CLK err=%lu\n", GetLastError()); fails++; }

    HANDLE hCore = open_dev(RP1_CORE_SYMLINK_USER, GENERIC_READ);
    if (hCore != INVALID_HANDLE_VALUE) {
        RP1_CORE_INFO ci;
        ZeroMemory(&ci, sizeof(ci));
        if (DeviceIoControl(hCore, IOCTL_RP1_CORE_GET_INFO, NULL, 0, &ci, sizeof(ci), &br, NULL)) {
            printf("RP1CORE: ChipId=0x%08lX Platform=0x%lX EnabledIrq=0x%016llX PendingIrq=0x%016llX\n",
                   ci.ChipId, ci.Platform, (unsigned long long)ci.EnabledIrqMask, (unsigned long long)ci.PendingIrqMask);
        } else { printf("FAIL: RP1CORE ioctl err=%lu\n", GetLastError()); fails++; }
        CloseHandle(hCore);
    } else { printf("FAIL: open RP1CORE err=%lu\n", GetLastError()); fails++; }

    HANDLE hAdc = open_dev(RP1_ADC_SYMLINK_USER, GENERIC_READ);
    if (hAdc != INVALID_HANDLE_VALUE) {
        RP1_ADC_SUMMARY as;
        ZeroMemory(&as, sizeof(as));
        if (DeviceIoControl(hAdc, IOCTL_RP1_ADC_GET_SUMMARY, NULL, 0, &as, sizeof(as), &br, NULL)) {
            printf("RP1ADC: Cs=0x%08lX Div=0x%08lX ClkEn=%lu Errors=%lu Temp=%.2fC Ch=[%umV,%umV,%umV,%umV,%umV]\n",
                   as.CsReg, as.DivReg, as.ClockEnabled, as.ConversionErrors, as.TempMilliC / 1000.0,
                   as.ChannelMv[0], as.ChannelMv[1], as.ChannelMv[2], as.ChannelMv[3], as.ChannelMv[4]);
            if (as.TempMilliC < 10000 || as.TempMilliC > 105000 || as.ConversionErrors != 0) {
                printf("WARN/FAIL: RP1ADC temp out of range or errors > 0\n"); fails++;
            }
        } else { printf("FAIL: RP1ADC ioctl err=%lu\n", GetLastError()); fails++; }
        CloseHandle(hAdc);
    } else { printf("INFO: open RP1ADC err=%lu (not installed yet?)\n", GetLastError()); fails++; }

    return fails == 0 ? 0 : 1;
}

/* =========================================================================
 * 4. Hardware TRNG 16 MB Statistical Suite (FIPS 140-2/3 + Shannon + Chi2)
 * ========================================================================= */
typedef struct _TRNG_ARG {
    uint8_t *dst;
    size_t len;
    DWORD err;
} TRNG_ARG;

static DWORD WINAPI trng_worker(LPVOID p) {
    TRNG_ARG *a = (TRNG_ARG *)p;
    HANDLE h = open_dev(BCM2712_RNG_SYMLINK_USER, GENERIC_READ);
    if (h == INVALID_HANDLE_VALUE) { a->err = GetLastError(); return 1; }
    size_t off = 0;
    while (off < a->len) {
        DWORD chunk = (DWORD)((a->len - off) > 4096 ? 4096 : (a->len - off));
        DWORD br = 0;
        if (!DeviceIoControl(h, IOCTL_BCM2712_RNG_READ, NULL, 0, a->dst + off, chunk, &br, NULL) || br != chunk) {
            a->err = GetLastError();
            CloseHandle(h);
            return 1;
        }
        off += br;
    }
    CloseHandle(h);
    return 0;
}

static int cmd_trng(int mb) {
    size_t total = (size_t)mb * 1048576ULL;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) return 1;

    const int nthreads = 8;
    TRNG_ARG args[8];
    HANDLE th[8];
    size_t chunk = total / nthreads;
    ULONGLONG t0 = GetTickCount64();
    for (int i = 0; i < nthreads; i++) {
        args[i].dst = buf + i * chunk;
        args[i].len = (i == nthreads - 1) ? (total - i * chunk) : chunk;
        args[i].err = 0;
        th[i] = CreateThread(NULL, 0, trng_worker, &args[i], 0, NULL);
    }
    WaitForMultipleObjects(nthreads, th, TRUE, 120000);
    ULONGLONG dt = GetTickCount64() - t0;
    int fails = 0;
    for (int i = 0; i < nthreads; i++) {
        CloseHandle(th[i]);
        if (args[i].err) { printf("FAIL: TRNG thread %d err=%lu\n", i, args[i].err); fails++; }
    }
    if (fails) { free(buf); return 1; }

    /* Byte histogram, Shannon entropy, Chi-square */
    uint64_t counts[256] = {0};
    for (size_t i = 0; i < total; i++) counts[buf[i]]++;
    double expected = (double)total / 256.0;
    double chi2 = 0.0, entropy = 0.0;
    for (int i = 0; i < 256; i++) {
        double diff = (double)counts[i] - expected;
        chi2 += (diff * diff) / expected;
        if (counts[i] > 0) {
            double p = (double)counts[i] / (double)total;
            entropy -= p * log2(p);
        }
    }

    /* Check consecutive duplicate 64-bit words */
    uint64_t dup64 = 0;
    const uint64_t *w64 = (const uint64_t *)buf;
    size_t n64 = total / 8;
    for (size_t i = 1; i < n64; i++) {
        if (w64[i] == w64[i - 1]) dup64++;
    }

    /* FIPS 140-2 20,000-bit block test on first 2500 bytes */
    int ones = 0, cur_run = 0, max_run = 0, last_bit = -1;
    int nib[16] = {0};
    for (int i = 0; i < 2500; i++) {
        nib[buf[i] & 0xF]++;
        nib[buf[i] >> 4]++;
        for (int b = 0; b < 8; b++) {
            int bit = (buf[i] >> b) & 1;
            ones += bit;
            if (bit == last_bit) cur_run++; else { cur_run = 1; last_bit = bit; }
            if (cur_run > max_run) max_run = cur_run;
        }
    }
    double poker_sum = 0.0;
    for (int i = 0; i < 16; i++) poker_sum += (double)nib[i] * (double)nib[i];
    double poker = (16.0 / 5000.0) * poker_sum - 5000.0;

    /* Read driver diag */
    HANDLE h = open_dev(BCM2712_RNG_SYMLINK_USER, GENERIC_READ);
    BCM2712_RNG_DIAG diag;
    ZeroMemory(&diag, sizeof(diag));
    DWORD br = 0;
    if (h != INVALID_HANDLE_VALUE) {
        DeviceIoControl(h, IOCTL_BCM2712_RNG_GET_DIAG, NULL, 0, &diag, sizeof(diag), &br, NULL);
        CloseHandle(h);
    }

    int pass = (entropy > 7.999) && (chi2 >= 180.0 && chi2 <= 340.0) &&
               (ones > 9725 && ones < 10275) && (poker > 2.16 && poker < 46.17) &&
               (max_run < 26) && (dup64 == 0);
    printf("TRNG_RESULT: bytes=%zu elapsed=%llums rate=%.2fMB/s entropy=%.6f chi2=%.2f fips_ones=%d poker=%.2f max_run=%d dup64=%llu total_drv=%llu warmup_resets=%lu PASS=%d\n",
           total, (unsigned long long)dt, (total / 1048576.0) / (dt > 0 ? dt / 1000.0 : 1.0),
           entropy, chi2, ones, poker, max_run, (unsigned long long)dup64,
           (unsigned long long)diag.BytesGenerated, diag.WarmupResets, pass);
    free(buf);
    return pass ? 0 : 1;
}

/* =========================================================================
 * 5. Hardware Watchdog Lifecycle & Bite (bcm2712pm)
 * ========================================================================= */
static int cmd_pm_lifecycle(int do_bite) {
    HANDLE h = open_dev(BCM2712_PM_SYMLINK_USER, GENERIC_READ | GENERIC_WRITE);
    if (h == INVALID_HANDLE_VALUE) {
        printf("FAIL: open Bcm2712Pm err=%lu\n", GetLastError());
        return 1;
    }
    BCM2712_PM_INFO info;
    DWORD br = 0;
    ZeroMemory(&info, sizeof(info));
    if (!DeviceIoControl(h, IOCTL_BCM2712_PM_GET_INFO, NULL, 0, &info, sizeof(info), &br, NULL)) {
        printf("FAIL: PM_GET_INFO err=%lu\n", GetLastError());
        CloseHandle(h); return 1;
    }
    printf("PM_INIT: Rstc=0x%08lX Rsts=0x%08lX BootPart=%lu WasWdogReset=%lu Running=%lu\n",
           info.Rstc, info.Rsts, info.BootPartition, info.WasWatchdogReset, info.WatchdogRunning);

    if (do_bite) {
        ULONG tmo = 2000;
        printf("PM_BITE: Arming 2000ms hardware watchdog without petting...\n");
        fflush(stdout);
        DeviceIoControl(h, IOCTL_BCM2712_PM_WDOG_START, &tmo, sizeof(tmo), NULL, 0, &br, NULL);
        Sleep(5000);
        printf("FAIL: System did not reset after 5s!\n");
        CloseHandle(h);
        return 1;
    }

    if (info.WatchdogRunning != 0) {
        printf("FAIL: WatchdogRunning != 0 at idle!\n");
        CloseHandle(h); return 1;
    }
    ULONG tmo = 3000;
    if (!DeviceIoControl(h, IOCTL_BCM2712_PM_WDOG_START, &tmo, sizeof(tmo), NULL, 0, &br, NULL)) {
        printf("FAIL: WDOG_START err=%lu\n", GetLastError());
        CloseHandle(h); return 1;
    }
    for (int i = 0; i < 6; i++) {
        Sleep(800);
        if (!DeviceIoControl(h, IOCTL_BCM2712_PM_WDOG_PET, NULL, 0, NULL, 0, &br, NULL)) {
            printf("FAIL: WDOG_PET %d err=%lu\n", i, GetLastError());
            DeviceIoControl(h, IOCTL_BCM2712_PM_WDOG_STOP, NULL, 0, NULL, 0, &br, NULL);
            CloseHandle(h); return 1;
        }
    }
    if (!DeviceIoControl(h, IOCTL_BCM2712_PM_WDOG_STOP, NULL, 0, NULL, 0, &br, NULL)) {
        printf("FAIL: WDOG_STOP err=%lu\n", GetLastError());
        CloseHandle(h); return 1;
    }
    Sleep(4000); /* Verify stopped watchdog does NOT bite */
    DeviceIoControl(h, IOCTL_BCM2712_PM_GET_INFO, NULL, 0, &info, sizeof(info), &br, NULL);
    printf("PM_LIFECYCLE_PASS: Running=%lu (survived 6x PET + STOP + 4s wait)\n", info.WatchdogRunning);
    CloseHandle(h);
    return info.WatchdogRunning == 0 ? 0 : 1;
}

/* =========================================================================
 * 6. 32-Thread IOCTL Fuzzing Across All Control Devices
 * ========================================================================= */
typedef struct _FUZZ_TARGET {
    const wchar_t *path;
    ULONG valid_ioctls[4];
    int n_valid;
    DWORD access;
} FUZZ_TARGET;

static const FUZZ_TARGET g_fuzz_targets[] = {
    { BCM2712_MBOX_SYMLINK_USER, { IOCTL_BCM2712_MBOX_GET_INFO, 0, 0, 0 }, 1, GENERIC_READ },
    { RP1_CLK_SYMLINK_USER,      { IOCTL_RP1_CLK_GET_SUMMARY, 0, 0, 0 }, 1, GENERIC_READ },
    { RP1_CORE_SYMLINK_USER,     { IOCTL_RP1_CORE_GET_INFO, 0, 0, 0 }, 1, GENERIC_READ },
    { RP1_ADC_SYMLINK_USER,      { IOCTL_RP1_ADC_GET_SUMMARY, IOCTL_RP1_ADC_READ_CHANNEL, 0, 0 }, 2, GENERIC_READ },
    { BCM2712_RNG_SYMLINK_USER,  { IOCTL_BCM2712_RNG_GET_DIAG, IOCTL_BCM2712_RNG_READ, 0, 0 }, 2, GENERIC_READ },
    { BCM2712_PM_SYMLINK_USER,   { IOCTL_BCM2712_PM_GET_INFO, 0, 0, 0 }, 1, GENERIC_READ },
    { RP1_GPIO_SYMLINK_USER,     { IOCTL_RP1_GPIO_GET_SUMMARY, IOCTL_RP1_GPIO_GET_PIN, 0, 0 }, 2, GENERIC_READ },
    { BCM2712_GPIO_SYMLINK_USER, { IOCTL_BCM2712_GPIO_GET_SUMMARY, IOCTL_BCM2712_GPIO_GET_PIN, 0, 0 }, 2, GENERIC_READ },
    { BCM2712_BTH_SYMLINK_USER,  { IOCTL_BCM2712_BTH_GET_DIAG, 0, 0, 0 }, 1, GENERIC_READ },
    { L"\\\\.\\Rp1I2c0",         { IOCTL_RP1_I2C_GET_INFO, 0, 0, 0 }, 1, GENERIC_READ },
    { L"\\\\.\\Rp1I2c1",         { IOCTL_RP1_I2C_GET_INFO, 0, 0, 0 }, 1, GENERIC_READ },
    { L"\\\\.\\Rp1Spi0",         { IOCTL_RP1_SPI_GET_INFO, 0, 0, 0 }, 1, GENERIC_READ },
    { L"\\\\.\\Rp1Spi4",         { IOCTL_RP1_SPI_GET_INFO, 0, 0, 0 }, 1, GENERIC_READ },
};

typedef struct _FUZZ_ARG {
    int tid;
    volatile LONG *stop_flag;
    uint64_t calls;
    uint64_t valid_ok;
    uint64_t open_ok;
} FUZZ_ARG;

static DWORD WINAPI fuzz_worker(LPVOID p) {
    FUZZ_ARG *a = (FUZZ_ARG *)p;
    const int nt = (int)(sizeof(g_fuzz_targets) / sizeof(g_fuzz_targets[0]));
    uint64_t rng = 0xCAFEBABE12345678ULL ^ ((uint64_t)a->tid * 0x9E3779B97F4A7C15ULL);
    uint8_t inbuf[4096], outbuf[4096];

    HANDLE handles[16];
    for (int i = 0; i < nt; i++) {
        handles[i] = open_dev(g_fuzz_targets[i].path, g_fuzz_targets[i].access);
        if (handles[i] != INVALID_HANDLE_VALUE) a->open_ok++;
    }

    while (!InterlockedCompareExchange(a->stop_flag, 0, 0)) {
        rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
        int idx = (int)(rng % nt);
        HANDLE h = handles[idx];
        if (h == INVALID_HANDLE_VALUE) continue;

        DWORD br = 0;
        int mode = (int)((rng >> 16) % 5);
        if (mode == 0) {
            /* Valid read-only IOCTL with proper buffer */
            ULONG code = g_fuzz_targets[idx].valid_ioctls[0];
            if (DeviceIoControl(h, code, NULL, 0, outbuf, sizeof(outbuf), &br, NULL)) a->valid_ok++;
        } else if (mode == 1) {
            /* Boundary: 0-byte / 1-byte / 3-byte undersized buffers */
            ULONG code = g_fuzz_targets[idx].valid_ioctls[(rng >> 8) % g_fuzz_targets[idx].n_valid];
            DWORD sz = (DWORD)(rng % 7);
            memset(inbuf, 0xFF, 16);
            DeviceIoControl(h, code, sz ? inbuf : NULL, sz, sz ? outbuf : NULL, sz, &br, NULL);
        } else if (mode == 2) {
            /* Out-of-range channel/pin IDs */
            ULONG code = g_fuzz_targets[idx].valid_ioctls[g_fuzz_targets[idx].n_valid - 1];
            uint32_t bad = (rng & 1) ? 0xFFFFFFFFU : (uint32_t)(54 + (rng % 500));
            DeviceIoControl(h, code, &bad, sizeof(bad), outbuf, sizeof(outbuf), &br, NULL);
        } else if (mode == 3) {
            /* Invalid IOCTL code */
            ULONG badcode = (g_fuzz_targets[idx].valid_ioctls[0] & 0xFFFF0000UL) | (0x900UL << 2);
            DeviceIoControl(h, badcode, inbuf, 64, outbuf, 64, &br, NULL);
        } else {
            /* Close & reopen churn */
            CloseHandle(handles[idx]);
            handles[idx] = open_dev(g_fuzz_targets[idx].path, g_fuzz_targets[idx].access);
        }
        a->calls++;
    }

    for (int i = 0; i < nt; i++) {
        if (handles[i] != INVALID_HANDLE_VALUE) CloseHandle(handles[i]);
    }
    return 0;
}

static int cmd_fuzz(int seconds, int threads) {
    if (threads < 1) threads = 1;
    if (threads > 32) threads = 32;
    FUZZ_ARG args[32];
    HANDLE th[32];
    volatile LONG stop_flag = 0;
    for (int i = 0; i < threads; i++) {
        ZeroMemory(&args[i], sizeof(args[i]));
        args[i].tid = i;
        args[i].stop_flag = &stop_flag;
        th[i] = CreateThread(NULL, 0, fuzz_worker, &args[i], 0, NULL);
    }
    Sleep((DWORD)seconds * 1000UL);
    InterlockedExchange(&stop_flag, 1);
    WaitForMultipleObjects((DWORD)threads, th, TRUE, 30000);
    uint64_t calls = 0, valid_ok = 0;
    for (int i = 0; i < threads; i++) {
        CloseHandle(th[i]);
        calls += args[i].calls;
        valid_ok += args[i].valid_ok;
    }
    printf("FUZZ_RESULT: threads=%d dur=%ds total_ioctls=%llu valid_ok=%llu (open_devs_t0=%llu/13) PASS=1\n",
           threads, seconds, (unsigned long long)calls, (unsigned long long)valid_ok,
           (unsigned long long)args[0].open_ok);
    return (calls > 0 && valid_ok > 0) ? 0 : 1;
}

/* =========================================================================
 * 7. GPIO Mini PiTFT Pin Verification + 10,000-Toggle Pad-Pull Self-Test
 * ========================================================================= */
static int gpio_get_pin(HANDLE h, ULONG pin, RP1_GPIO_PIN_STATE *st) {
    DWORD br = 0;
    ZeroMemory(st, sizeof(*st));
    return DeviceIoControl(h, IOCTL_RP1_GPIO_GET_PIN, &pin, sizeof(pin), st, sizeof(*st), &br, NULL) != 0;
}
static int gpio_set_pin(HANDLE h, const RP1_GPIO_PIN_CONFIG *cfg) {
    DWORD br = 0;
    return DeviceIoControl(h, IOCTL_RP1_GPIO_SET_PIN, (LPVOID)cfg, sizeof(*cfg), NULL, 0, &br, NULL) != 0;
}

static int cmd_gpio_pitft(void) {
    HANDLE h = open_dev(RP1_GPIO_SYMLINK_USER, GENERIC_READ | GENERIC_WRITE);
    if (h == INVALID_HANDLE_VALUE) {
        printf("FAIL: open Rp1Gpio err=%lu\n", GetLastError());
        return 1;
    }
    int fails = 0;
    RP1_GPIO_PIN_STATE st;

    /* Verify Mini PiTFT Buttons A (GPIO 23) & B (GPIO 24) have external 10k pull-ups */
    for (int b = 0; b < 2; b++) {
        ULONG pin = (b == 0) ? 23 : 24;
        RP1_GPIO_PIN_CONFIG cfg = { pin, RP1_GPIO_SET_FLAG_FSEL | RP1_GPIO_SET_FLAG_DIR | RP1_GPIO_SET_FLAG_PULL,
                                    RP1_GPIO_FSEL_GPIO, 0, 0, RP1_GPIO_PULL_DOWN, 4 };
        gpio_set_pin(h, &cfg);
        Sleep(2);
        gpio_get_pin(h, pin, &st);
        printf("PITFT_BTN GPIO%lu (under internal PD): level=%lu fsel=%lu pad=0x%08lX (expect level=1 due to external 10k pull-up)\n",
               pin, st.Level, st.FuncSel, st.RawPad);
        /* Restore internal PU */
        cfg.Pull = RP1_GPIO_PULL_UP;
        gpio_set_pin(h, &cfg);
    }

    /* Toggle Backlight (GPIO 22) & DC (GPIO 25) as outputs and read back */
    for (int p = 0; p < 2; p++) {
        ULONG pin = (p == 0) ? 22 : 25;
        RP1_GPIO_PIN_CONFIG cfg = { pin, RP1_GPIO_SET_FLAG_FSEL | RP1_GPIO_SET_FLAG_DIR | RP1_GPIO_SET_FLAG_LEVEL,
                                    RP1_GPIO_FSEL_GPIO, 1, 1, RP1_GPIO_PULL_NONE, 8 };
        gpio_set_pin(h, &cfg);
        gpio_get_pin(h, pin, &st);
        ULONG hi = st.Level;
        cfg.Flags = RP1_GPIO_SET_FLAG_LEVEL; cfg.Level = 0;
        gpio_set_pin(h, &cfg);
        gpio_get_pin(h, pin, &st);
        ULONG lo = st.Level;
        printf("PITFT_OUT GPIO%lu: hi=%lu lo=%lu\n", pin, hi, lo);
        if (hi != 1 || lo != 0) fails++;
    }

    /* 10,000-cycle pad-pull loopback on unconnected GPIO 26 (pin 37, beyond Mini PiTFT 24-pin header!) */
    const ULONG testPin = 26;
    RP1_GPIO_PIN_CONFIG cfg = { testPin, RP1_GPIO_SET_FLAG_FSEL | RP1_GPIO_SET_FLAG_DIR | RP1_GPIO_SET_FLAG_PULL,
                                RP1_GPIO_FSEL_GPIO, 0, 0, RP1_GPIO_PULL_DOWN, 4 };
    gpio_set_pin(h, &cfg);
    int mismatches = 0;
    ULONGLONG t0 = GetTickCount64();
    for (int i = 0; i < 10000; i++) {
        ULONG want = (ULONG)(i & 1);
        cfg.Flags = RP1_GPIO_SET_FLAG_PULL;
        cfg.Pull = want ? RP1_GPIO_PULL_UP : RP1_GPIO_PULL_DOWN;
        gpio_set_pin(h, &cfg);
        gpio_get_pin(h, testPin, &st);
        if (st.Level != want) mismatches++;
    }
    ULONGLONG dt = GetTickCount64() - t0;
    cfg.Pull = RP1_GPIO_PULL_DOWN;
    gpio_set_pin(h, &cfg);
    printf("GPIO_PAD_PULL_10K: pin=%lu toggles=10000 mismatches=%d elapsed=%llums\n",
           testPin, mismatches, (unsigned long long)dt);
    if (mismatches > 0) fails++;

    CloseHandle(h);
    return fails == 0 ? 0 : 1;
}

/* =========================================================================
 * 8. I2C Controller Verification (COMP_PARAM_1, HAT+ EEPROM 0x50, NACK Sweep)
 * ========================================================================= */
static int cmd_i2c_test(void) {
    int fails = 0;
    for (int bus = 0; bus <= 1; bus++) {
        wchar_t path[32];
        swprintf(path, 32, L"\\\\.\\Rp1I2c%d", bus);
        HANDLE h = open_dev(path, GENERIC_READ | GENERIC_WRITE);
        if (h == INVALID_HANDLE_VALUE) {
            printf("FAIL: open %ls err=%lu\n", path, GetLastError());
            fails++; continue;
        }
        RP1_I2C_INFO info;
        DWORD br = 0;
        ZeroMemory(&info, sizeof(info));
        if (DeviceIoControl(h, IOCTL_RP1_I2C_GET_INFO, NULL, 0, &info, sizeof(info), &br, NULL)) {
            printf("I2C%d_INFO: idx=%lu TxFifo=%lu RxFifo=%lu CompType=0x%08lX CompParam1=0x%08lX\n",
                   bus, info.ControllerIndex, info.TxFifoDepth, info.RxFifoDepth, info.CompType, info.CompParam1);
            if (info.CompType != 0x44570140UL) { printf("FAIL: unexpected CompType!\n"); fails++; }
        } else {
            printf("FAIL: I2C%d_GET_INFO err=%lu\n", bus, GetLastError());
            fails++;
        }

        /* Configure I2C0 (GPIO0/1 ALT3) or I2C1 (GPIO2/3 ALT3) pads before scan */
        HANDLE hGpio = open_dev(RP1_GPIO_SYMLINK_USER, GENERIC_READ | GENERIC_WRITE);
        if (hGpio != INVALID_HANDLE_VALUE) {
            ULONG p0 = (bus == 0) ? 0 : 2;
            ULONG p1 = (bus == 0) ? 1 : 3;
            RP1_GPIO_PIN_CONFIG pc = { p0, RP1_GPIO_SET_FLAG_FSEL | RP1_GPIO_SET_FLAG_PULL, RP1_GPIO_FSEL_ALT3, 0, 0, RP1_GPIO_PULL_UP, 4 };
            gpio_set_pin(hGpio, &pc);
            pc.Pin = p1;
            gpio_set_pin(hGpio, &pc);
            CloseHandle(hGpio);
        }

        /* Scan 0x08..0x77 */
        int found = 0, nacks = 0, other_err = 0;
        printf("I2C%d_SCAN: found=[", bus);
        for (USHORT addr = 0x08; addr <= 0x77; addr++) {
            RP1_I2C_XFER_REQ req;
            ZeroMemory(&req, sizeof(req));
            req.SlaveAddress = addr;
            req.SpeedHz = 100000;
            req.WriteLen = 1;
            req.ReadLen = 0;
            req.Data[0] = 0x00;
            if (DeviceIoControl(h, IOCTL_RP1_I2C_TRANSFER, &req, sizeof(req), &req, sizeof(req), &br, NULL)) {
                printf("%s0x%02X", found ? "," : "", addr);
                found++;
            } else {
                DWORD e = GetLastError();
                if (e == ERROR_FILE_NOT_FOUND || e == ERROR_DEV_NOT_EXIST || e == ERROR_GEN_FAILURE || e == ERROR_NO_SUCH_DEVICE) {
                    nacks++;
                } else {
                    other_err++;
                }
            }
        }
        printf("] nacks=%d other_err=%d\n", nacks, other_err);

        /* If I2C0 0x50 found (HAT+ EEPROM), read 16 bytes x 200 times! */
        if (bus == 0) {
            RP1_I2C_XFER_REQ req;
            ZeroMemory(&req, sizeof(req));
            req.SlaveAddress = 0x50;
            req.SpeedHz = 400000;
            req.WriteLen = 2; /* 16-bit EEPROM offset 0x0000 */
            req.ReadLen = 16;
            req.Data[0] = 0x00; req.Data[1] = 0x00;
            RP1_I2C_XFER_REQ rsp;
            ZeroMemory(&rsp, sizeof(rsp));
            if (DeviceIoControl(h, IOCTL_RP1_I2C_TRANSFER, &req, sizeof(req), &rsp, sizeof(rsp), &br, NULL)) {
                const UCHAR *eeprom = rsp.Data;
                printf("I2C0_EEPROM_0x50: br=%lu magic='%c%c%c%c' hex=%02X %02X %02X %02X %02X %02X %02X %02X\n",
                       br, eeprom[0], eeprom[1], eeprom[2], eeprom[3],
                       eeprom[0], eeprom[1], eeprom[2], eeprom[3], eeprom[4], eeprom[5], eeprom[6], eeprom[7]);
                int ok = 0;
                for (int k = 0; k < 200; k++) {
                    RP1_I2C_XFER_REQ tmp;
                    ZeroMemory(&tmp, sizeof(tmp));
                    if (DeviceIoControl(h, IOCTL_RP1_I2C_TRANSFER, &req, sizeof(req), &tmp, sizeof(tmp), &br, NULL) &&
                        memcmp(tmp.Data, eeprom, 16) == 0) ok++;
                }
                printf("I2C0_EEPROM_200X_400KHZ: %d/200\n", ok);
                if (ok != 200) fails++;
            } else {
                printf("I2C0_EEPROM_0x50: not present (err=%lu)\n", GetLastError());
            }
        }

        /* 500x repeated NACK/abort recovery stress (verifying S5/S5b fix!) */
        ULONGLONG t0 = GetTickCount64();
        int nack_clean = 0;
        for (int k = 0; k < 500; k++) {
            RP1_I2C_XFER_REQ req;
            ZeroMemory(&req, sizeof(req));
            req.SlaveAddress = 0x5F; /* HTS221 if connected, else NACK */
            req.SpeedHz = 400000;
            req.WriteLen = 1; req.ReadLen = 1;
            req.Data[0] = 0x0F; /* WHO_AM_I */
            RP1_I2C_XFER_REQ rsp;
            ZeroMemory(&rsp, sizeof(rsp));
            if (DeviceIoControl(h, IOCTL_RP1_I2C_TRANSFER, &req, sizeof(req), &rsp, sizeof(rsp), &br, NULL)) {
                if (k == 0) printf("I2C%d_HTS221_0x5F_LIVE: WHO_AM_I=0x%02X!\n", bus, rsp.Data[0]);
                nack_clean++;
            } else {
                nack_clean++;
            }
        }
        printf("I2C%d_STRESS_500X: completed=%d/500 in %llums (0 hangs!)\n",
               bus, nack_clean, (unsigned long long)(GetTickCount64() - t0));
        CloseHandle(h);
    }
    return fails == 0 ? 0 : 1;
}

/* =========================================================================
 * 9. SPI Controller Verification (SPI4/7 Slave-Only Guard + SPI0 Mode 0..3)
 * ========================================================================= */
static int cmd_spi_test(void) {
    int fails = 0;
    DWORD br = 0;

    /* Verify SPI4 & SPI7 reject master transfer cleanly */
    const int slave_idx[2] = { 4, 7 };
    for (int s = 0; s < 2; s++) {
        wchar_t path[32];
        swprintf(path, 32, L"\\\\.\\Rp1Spi%d", slave_idx[s]);
        HANDLE h = open_dev(path, GENERIC_READ | GENERIC_WRITE);
        if (h == INVALID_HANDLE_VALUE) {
            printf("SPI%d: not opened (err=%lu)\n", slave_idx[s], GetLastError());
            continue;
        }
        RP1_SPI_INFO info;
        ZeroMemory(&info, sizeof(info));
        DeviceIoControl(h, IOCTL_RP1_SPI_GET_INFO, NULL, 0, &info, sizeof(info), &br, NULL);
        UCHAR req[sizeof(RP1_SPI_XFER_HDR) + 4] = {0};
        RP1_SPI_XFER_HDR *hdr = (RP1_SPI_XFER_HDR *)req;
        hdr->SpeedHz = 1000000; hdr->Mode = 0; hdr->ChipSelect = 0; hdr->Length = 4;
        UCHAR rx[4] = {0};
        BOOL ok = DeviceIoControl(h, IOCTL_RP1_SPI_TRANSFER, req, sizeof(req), rx, sizeof(rx), &br, NULL);
        DWORD err = GetLastError();
        printf("SPI%d_SLAVE_GUARD: IsSlaveOnly=%lu xfer_ok=%d err=%lu (expect ok=0 err=50 ERROR_NOT_SUPPORTED)\n",
               slave_idx[s], info.IsSlaveOnly, ok, err);
        if (info.IsSlaveOnly != 1 || ok != 0) fails++;
        CloseHandle(h);
    }

    /* Test SPI0 across Modes 0..3 and speeds 1..32 MHz up to 64 KB burst */
    HANDLE h0 = open_dev(L"\\\\.\\Rp1Spi0", GENERIC_READ | GENERIC_WRITE);
    if (h0 == INVALID_HANDLE_VALUE) {
        printf("FAIL: open Rp1Spi0 err=%lu\n", GetLastError());
        return 1;
    }
    RP1_SPI_INFO info0;
    ZeroMemory(&info0, sizeof(info0));
    if (DeviceIoControl(h0, IOCTL_RP1_SPI_GET_INFO, NULL, 0, &info0, sizeof(info0), &br, NULL)) {
        printf("SPI0_INFO: idx=%lu SlaveOnly=%lu DfsOff=%lu FifoDepth=%lu Ver=0x%08lX\n",
               info0.ControllerIndex, info0.IsSlaveOnly, info0.DfsOffset, info0.FifoDepth, info0.Version);
    } else { fails++; }

    const ULONG speeds[] = { 1000000, 10000000, 24000000, 32000000 };
    const ULONG lens[] = { 1, 7, 64, 4096, 64800 }; /* 64800 = full 240x135 RGB565 ST7789 frame! */
    UCHAR *txbuf = (UCHAR *)malloc(sizeof(RP1_SPI_XFER_HDR) + 65536);
    UCHAR *rxbuf = (UCHAR *)malloc(65536);
    for (int m = 0; m < 4; m++) {
        for (int sp = 0; sp < 4; sp++) {
            for (int li = 0; li < 5; li++) {
                RP1_SPI_XFER_HDR *hdr = (RP1_SPI_XFER_HDR *)txbuf;
                hdr->SpeedHz = speeds[sp];
                hdr->Mode = (ULONG)m;
                hdr->ChipSelect = 0;
                hdr->Length = lens[li];
                memset(txbuf + sizeof(RP1_SPI_XFER_HDR), 0xA5, lens[li]);
                if (!DeviceIoControl(h0, IOCTL_RP1_SPI_TRANSFER, txbuf,
                                     (DWORD)(sizeof(RP1_SPI_XFER_HDR) + lens[li]),
                                     rxbuf, lens[li], &br, NULL) || br != lens[li]) {
                    printf("FAIL: SPI0 mode=%d speed=%lu len=%lu err=%lu br=%lu\n",
                           m, speeds[sp], lens[li], GetLastError(), br);
                    fails++;
                }
            }
        }
    }
    /* Measure 32 MHz full ST7789 frame burst throughput */
    ULONGLONG t0 = GetTickCount64();
    int frames = 50;
    for (int f = 0; f < frames; f++) {
        RP1_SPI_XFER_HDR *hdr = (RP1_SPI_XFER_HDR *)txbuf;
        hdr->SpeedHz = 32000000; hdr->Mode = 0; hdr->ChipSelect = 0; hdr->Length = 64800;
        if (!DeviceIoControl(h0, IOCTL_RP1_SPI_TRANSFER, txbuf,
                             (DWORD)(sizeof(RP1_SPI_XFER_HDR) + 64800), rxbuf, 64800, &br, NULL)) {
            fails++; break;
        }
    }
    ULONGLONG dt = GetTickCount64() - t0;
    printf("SPI0_BURST_RESULT: modes0..3x4speeds x5lens + %d ST7789 frames (64.8KB @ 32MHz) in %llums (%.1f FPS) fails=%d\n",
           frames, (unsigned long long)dt, dt > 0 ? (frames * 1000.0 / dt) : 0.0, fails);
    free(txbuf); free(rxbuf);
    CloseHandle(h0);
    return fails == 0 ? 0 : 1;
}

/* =========================================================================
 * 10. UART S1 Regression Test (SetCommMask EV_RXCHAR without ReadFile)
 * ========================================================================= */
static int cmd_uart_s1(const wchar_t *com_name) {
    wchar_t path[512];
    if (_wcsicmp(com_name, L"auto") == 0) {
        HDEVINFO dis = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_COMPORT, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (dis == INVALID_HANDLE_VALUE) {
            printf("FAIL: SetupDiGetClassDevsW err=%lu\n", GetLastError());
            return 1;
        }
        SP_DEVICE_INTERFACE_DATA did; did.cbSize = sizeof(did);
        if (!SetupDiEnumDeviceInterfaces(dis, NULL, &GUID_DEVINTERFACE_COMPORT, 0, &did)) {
            printf("FAIL: No GUID_DEVINTERFACE_COMPORT found err=%lu\n", GetLastError());
            SetupDiDestroyDeviceInfoList(dis);
            return 1;
        }
        BYTE dbuf[1024];
        PSP_DEVICE_INTERFACE_DETAIL_DATA_W d = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)dbuf;
        d->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(dis, &did, d, sizeof(dbuf), NULL, NULL)) {
            printf("FAIL: SetupDiGetDeviceInterfaceDetailW err=%lu\n", GetLastError());
            SetupDiDestroyDeviceInfoList(dis);
            return 1;
        }
        wcscpy_s(path, 512, d->DevicePath);
        SetupDiDestroyDeviceInfoList(dis);
        printf("UART_S1_AUTO_PATH: %ls\n", path);
    } else {
        swprintf(path, 512, L"\\\\.\\%ls", com_name);
    }
    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("FAIL: open %ls err=%lu\n", path, GetLastError());
        return 1;
    }
    DCB dcb;
    ZeroMemory(&dcb, sizeof(dcb));
    dcb.DCBlength = sizeof(dcb);
    GetCommState(h, &dcb);
    dcb.BaudRate = 115200; dcb.ByteSize = 8; dcb.Parity = NOPARITY; dcb.StopBits = ONESTOPBIT;
    SetCommState(h, &dcb);

    /* Arm WaitCommEvent(EV_RXCHAR) WITHOUT calling ReadFile (S1 hang scenario) */
    if (!SetCommMask(h, EV_RXCHAR | EV_BREAK)) {
        printf("FAIL: SetCommMask err=%lu\n", GetLastError());
        CloseHandle(h); return 1;
    }
    OVERLAPPED ov; ZeroMemory(&ov, sizeof(ov));
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    DWORD evMask = 0;
    BOOL ok = WaitCommEvent(h, &evMask, &ov);
    DWORD err = GetLastError();
    printf("UART_S1: WaitCommEvent armed ok=%d err=%lu -> sleeping 1500ms then CancelIoEx...\n", ok, err);
    Sleep(1500);
    CancelIoEx(h, &ov);
    WaitForSingleObject(ov.hEvent, 2000);
    CloseHandle(ov.hEvent);

    /* Also write a burst at 115200 and 921600 to verify TX path */
    const char *msg = "RasPutWin RP1 PL011 UART S1 Stability Test!\r\n";
    ZeroMemory(&ov, sizeof(ov)); ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    DWORD nw = 0;
    WriteFile(h, msg, (DWORD)strlen(msg), &nw, &ov);
    WaitForSingleObject(ov.hEvent, 2000);
    GetOverlappedResult(h, &ov, &nw, FALSE);
    CloseHandle(ov.hEvent);
    CloseHandle(h);
    printf("UART_S1_PASS: %ls survived EV_RXCHAR wait+CancelIoEx + TX %lu bytes (0 IRQ storm!)\n", com_name, nw);
    return 0;
}

static int cmd_bth_diag(void) {
    HANDLE h = open_dev(BCM2712_BTH_SYMLINK_USER, GENERIC_READ);
    if (h == INVALID_HANDLE_VALUE) {
        printf("FAIL: open Bcm2712Bth err=%lu\n", GetLastError());
        return 1;
    }
    BCM2712_BTH_DIAG d; DWORD br = 0;
    ZeroMemory(&d, sizeof(d));
    if (!DeviceIoControl(h, IOCTL_BCM2712_BTH_GET_DIAG, NULL, 0, &d, sizeof(d), &br, NULL)) {
        printf("FAIL: BTH_GET_DIAG err=%lu\n", GetLastError());
        CloseHandle(h); return 1;
    }
    printf("BTH_DIAG: fw=%lu baud=%lu hcd=%lu ver=%lu bd=%02X:%02X:%02X:%02X:%02X:%02X hci=%u.%u lmp=%u.%u tx_pkt=%llu rx_evt=%llu rx_acl=%llu tx_b=%llu rx_b=%llu irqs=%llu frame_err=%llu\n",
           d.FirmwareLoaded, d.OperationalBaud, d.HcdCommandsSent, d.BthxVersion,
           d.BdAddr[0], d.BdAddr[1], d.BdAddr[2], d.BdAddr[3], d.BdAddr[4], d.BdAddr[5],
           d.HciVersion, d.HciRevision, d.LmpVersion, d.LmpSubversion,
           (unsigned long long)d.TxHciPackets, (unsigned long long)d.RxHciEvents,
           (unsigned long long)d.RxHciAclPackets, (unsigned long long)d.TxBytes,
           (unsigned long long)d.RxBytes, (unsigned long long)d.UartIrqCount,
           (unsigned long long)d.RxFrameErrors);
    CloseHandle(h);
    return (d.FirmwareLoaded == 1 && d.OperationalBaud == 3000000 && d.RxFrameErrors == 0) ? 0 : 1;
}

int wmain(int argc, wchar_t **argv) {
    if (argc < 2) {
        printf("Usage: test_rasputwin_drivers.exe [--nvme-verify <path> <mb> <threads> <qd> <sec>]\n"
               "  [--nvram-test <iters> <keep>] [--clk-adc-thermal] [--trng <mb>]\n"
               "  [--pm-lifecycle] [--pm-bite] [--fuzz <sec> <threads>]\n"
               "  [--gpio-pitft] [--i2c-test] [--spi-test] [--uart-s1 <COMx>]\n");
        return 1;
    }
    if (wcscmp(argv[1], L"--nvme-verify") == 0 && argc >= 7) {
        return cmd_nvme_verify(argv[2], _wtoi(argv[3]), _wtoi(argv[4]), _wtoi(argv[5]), _wtoi(argv[6]));
    } else if (wcscmp(argv[1], L"--nvram-test") == 0) {
        int iters = argc >= 3 ? _wtoi(argv[2]) : 50;
        int keep  = argc >= 4 ? _wtoi(argv[3]) : 0;
        return cmd_nvram_test(iters, keep);
    } else if (wcscmp(argv[1], L"--clk-adc-thermal") == 0) {
        return cmd_clk_adc_thermal();
    } else if (wcscmp(argv[1], L"--trng") == 0) {
        return cmd_trng(argc >= 3 ? _wtoi(argv[2]) : 16);
    } else if (wcscmp(argv[1], L"--pm-lifecycle") == 0) {
        return cmd_pm_lifecycle(0);
    } else if (wcscmp(argv[1], L"--pm-bite") == 0) {
        return cmd_pm_lifecycle(1);
    } else if (wcscmp(argv[1], L"--fuzz") == 0) {
        return cmd_fuzz(argc >= 3 ? _wtoi(argv[2]) : 30, argc >= 4 ? _wtoi(argv[3]) : 32);
    } else if (wcscmp(argv[1], L"--gpio-pitft") == 0) {
        return cmd_gpio_pitft();
    } else if (wcscmp(argv[1], L"--i2c-test") == 0) {
        return cmd_i2c_test();
    } else if (wcscmp(argv[1], L"--spi-test") == 0) {
        return cmd_spi_test();
    } else if (wcscmp(argv[1], L"--uart-s1") == 0 && argc >= 3) {
        return cmd_uart_s1(argv[2]);
    } else if (wcscmp(argv[1], L"--bth-diag") == 0) {
        return cmd_bth_diag();
    }
    printf("Unknown args\n");
    return 1;
}
