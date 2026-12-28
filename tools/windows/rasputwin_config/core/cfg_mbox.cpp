/*
 * RasPutWin Config - BCM2712 VPU Mailbox, Live SPI EEPROM Reader & Safe Stager
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "cfg_common.h"

#include <algorithm>
#include <bcrypt.h>
#include <cstdio>
#include <cstring>
#include <ctime>

#pragma comment(lib, "bcrypt.lib")

namespace rpw {

namespace {

static constexpr ULONG kMboxTagSetSpiEeprom = 0x0003809EUL;
static constexpr ULONG kSpiCmdRead          = 0UL;
static constexpr ULONG kSpiReadChunkBytes   = 2048UL; // Fits well inside bcm2712mbox 4032 B DMA limit

bool WriteAllBytesAtomic(const std::wstring& targetPath, const void* data, size_t size, std::wstring& outErr) {
    std::wstring tmpPath = targetPath + L".tmp";
    HANDLE h = CreateFileW(
        tmpPath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        outErr = L"Failed to create " + tmpPath + L": " + FormatWin32Error(GetLastError());
        return false;
    }

    const uint8_t* ptr = static_cast<const uint8_t*>(data);
    size_t remaining = size;
    while (remaining > 0) {
        DWORD toWrite = (remaining > 65536u) ? 65536u : static_cast<DWORD>(remaining);
        DWORD written = 0;
        if (!WriteFile(h, ptr, toWrite, &written, nullptr) || written != toWrite) {
            DWORD err = GetLastError();
            CloseHandle(h);
            DeleteFileW(tmpPath.c_str());
            outErr = L"Write failed for " + tmpPath + L": " + FormatWin32Error(err);
            return false;
        }
        ptr += written;
        remaining -= written;
    }

    FlushFileBuffers(h);
    CloseHandle(h);

    if (!MoveFileExW(tmpPath.c_str(), targetPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DWORD err = GetLastError();
        DeleteFileW(tmpPath.c_str());
        outErr = L"Failed to commit " + targetPath + L": " + FormatWin32Error(err);
        return false;
    }
    return true;
}

} // namespace

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) {
        return L"";
    }
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) {
        return L"";
    }
    std::wstring w(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], len);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) {
        return "";
    }
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return "";
    }
    std::string s(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &s[0], len, nullptr, nullptr);
    return s;
}

std::wstring FormatWin32Error(DWORD err) {
    wchar_t* msgBuf = nullptr;
    DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    DWORD len = FormatMessageW(flags, nullptr, err, 0, reinterpret_cast<LPWSTR>(&msgBuf), 0, nullptr);
    std::wstring out;
    if (len > 0 && msgBuf != nullptr) {
        out.assign(msgBuf, len);
        while (!out.empty() && (out.back() == L'\r' || out.back() == L'\n' || out.back() == L' ')) {
            out.pop_back();
        }
        LocalFree(msgBuf);
    } else {
        wchar_t buf[64];
        swprintf_s(buf, L"Win32 Error %lu (0x%08lX)", err, err);
        out = buf;
    }
    return out;
}

std::wstring FormatEpochUtc(uint32_t epoch) {
    if (epoch == 0u) {
        return L"Unknown";
    }
    __time64_t t = static_cast<__time64_t>(epoch);
    struct tm gmt = {};
    if (_gmtime64_s(&gmt, &t) != 0) {
        return L"Invalid timestamp";
    }
    wchar_t buf[64];
    swprintf_s(
        buf,
        L"%04d-%02d-%02d %02d:%02d:%02d UTC",
        gmt.tm_year + 1900,
        gmt.tm_mon + 1,
        gmt.tm_mday,
        gmt.tm_hour,
        gmt.tm_min,
        gmt.tm_sec);
    return buf;
}

std::wstring FormatEpochDate(uint32_t epoch) {
    if (epoch == 0u) {
        return L"Unknown";
    }
    __time64_t t = static_cast<__time64_t>(epoch);
    struct tm gmt = {};
    if (_gmtime64_s(&gmt, &t) != 0) {
        return L"Unknown";
    }
    wchar_t buf[32];
    swprintf_s(buf, L"%04d-%02d-%02d", gmt.tm_year + 1900, gmt.tm_mon + 1, gmt.tm_mday);
    return buf;
}

bool QueryMboxSummary(BCM2712_MBOX_SUMMARY& outSummary, std::wstring& outErr) {
    RtlZeroMemory(&outSummary, sizeof(outSummary));
    HANDLE h = CreateFileW(
        BCM2712_MBOX_SYMLINK_USER,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        outErr = L"Cannot open \\\\.\\Bcm2712Mbox: " + FormatWin32Error(GetLastError());
        return false;
    }

    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(
        h,
        IOCTL_BCM2712_MBOX_GET_INFO,
        nullptr,
        0,
        &outSummary,
        sizeof(outSummary),
        &bytes,
        nullptr);
    DWORD err = GetLastError();

    // On Raspberry Pi 5 pieeprom, batched GET_BOARD_* tags in older bcm2712mbox builds
    // can leave ArmMaxClockHz / FirmwareRevision at 0; query them directly once and cache.
    if (ok && bytes >= sizeof(outSummary)) {
        static bool  s_ProbedFallback = false;
        static ULONG s_CachedMaxArmHz = 0UL;
        static ULONG s_CachedFwRev    = 0UL;

        if (!s_ProbedFallback && (outSummary.ArmMaxClockHz == 0UL || outSummary.FirmwareRevision == 0UL)) {
            s_ProbedFallback = true;

            ULONG maxClkProp[8] = {};
            maxClkProp[0] = sizeof(maxClkProp);
            maxClkProp[1] = RPI_FIRMWARE_STATUS_REQUEST;
            maxClkProp[2] = RPI_FIRMWARE_TAG_GET_MAX_CLOCK_RATE;
            maxClkProp[3] = 8UL;
            maxClkProp[4] = 4UL;
            maxClkProp[5] = RPI_CLK_ID_ARM;
            DWORD retBytes = 0;
            if (DeviceIoControl(
                    h,
                    IOCTL_BCM2712_MBOX_PROPERTY,
                    maxClkProp,
                    sizeof(maxClkProp),
                    maxClkProp,
                    sizeof(maxClkProp),
                    &retBytes,
                    nullptr) &&
                retBytes == sizeof(maxClkProp) &&
                maxClkProp[1] == RPI_FIRMWARE_STATUS_SUCCESS)
            {
                s_CachedMaxArmHz = maxClkProp[6];
            }

            ULONG fwProp[8] = {};
            fwProp[0] = 28UL; // 7 words: [size, status, tag, val_len=4, req=0, val=0, end=0]
            fwProp[1] = RPI_FIRMWARE_STATUS_REQUEST;
            fwProp[2] = RPI_FIRMWARE_TAG_GET_FW_REV;
            fwProp[3] = 4UL;
            fwProp[4] = 0UL;
            retBytes = 0;
            if (DeviceIoControl(
                    h,
                    IOCTL_BCM2712_MBOX_PROPERTY,
                    fwProp,
                    28UL,
                    fwProp,
                    28UL,
                    &retBytes,
                    nullptr) &&
                retBytes == 28UL &&
                fwProp[1] == RPI_FIRMWARE_STATUS_SUCCESS)
            {
                s_CachedFwRev = fwProp[5];
            }
        }

        if (outSummary.ArmMaxClockHz == 0UL && s_CachedMaxArmHz != 0UL) {
            outSummary.ArmMaxClockHz = s_CachedMaxArmHz;
        }
        if (outSummary.FirmwareRevision == 0UL && s_CachedFwRev != 0UL) {
            outSummary.FirmwareRevision = s_CachedFwRev;
        }
    }

    CloseHandle(h);

    if (!ok || bytes < sizeof(outSummary)) {
        outErr = L"IOCTL_BCM2712_MBOX_GET_INFO failed: " + FormatWin32Error(err);
        return false;
    }
    return true;
}

bool ReadLiveSpiEeprom(
    std::vector<uint8_t>& outImage2MB,
    std::function<void(uint32_t bytesRead, uint32_t totalBytes)> progressCb,
    std::wstring& outErr)
{
    HANDLE h = CreateFileW(
        BCM2712_MBOX_SYMLINK_USER,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        outErr = L"Cannot open \\\\.\\Bcm2712Mbox: " + FormatWin32Error(GetLastError());
        return false;
    }

    outImage2MB.assign(kEepromImageSize, 0xFFu);

    // Property buffer layout matching TF-A rpi5_spi_xfer (SPI_CMD_READ = 0):
    // [0] total_bytes = 20 + 12 + len + 4 = 36 + len
    // [1] status = 0
    // [2] tag = 0x0003809E
    // [3] val_buf_size = 12 + len
    // [4] req_size = 12 + len
    // [5] cmd = SPI_CMD_READ (0)
    // [6] spi_addr
    // [7] len
    // [8 .. 8 + len/4 - 1] data buffer
    // [8 + len/4] end tag = 0
    const ULONG bufBytes = 36UL + kSpiReadChunkBytes;
    std::vector<ULONG> propBuf(bufBytes / sizeof(ULONG), 0UL);

    for (uint32_t addr = 0; addr < kEepromImageSize; addr += kSpiReadChunkBytes) {
        bool chunkOk = false;
        DWORD lastErr = ERROR_SUCCESS;

        // Retry up to 3 times in case EL3 CPPC FIQ briefly contends for Mailbox 0.
        for (int attempt = 0; attempt < 3; ++attempt) {
            std::fill(propBuf.begin(), propBuf.end(), 0UL);
            propBuf[0] = bufBytes;
            propBuf[1] = RPI_FIRMWARE_STATUS_REQUEST;
            propBuf[2] = kMboxTagSetSpiEeprom;
            propBuf[3] = 12UL + kSpiReadChunkBytes;
            propBuf[4] = 12UL + kSpiReadChunkBytes;
            propBuf[5] = kSpiCmdRead;
            propBuf[6] = addr;
            propBuf[7] = kSpiReadChunkBytes;

            DWORD returned = 0;
            BOOL ok = DeviceIoControl(
                h,
                IOCTL_BCM2712_MBOX_PROPERTY,
                propBuf.data(),
                bufBytes,
                propBuf.data(),
                bufBytes,
                &returned,
                nullptr);
            lastErr = GetLastError();

            if (ok &&
                returned == bufBytes &&
                propBuf[1] == RPI_FIRMWARE_STATUS_SUCCESS &&
                (propBuf[4] & 0x80000000UL) != 0UL &&
                (propBuf[5] & 0x80000000UL) == 0UL)
            {
                std::memcpy(outImage2MB.data() + addr, &propBuf[8], kSpiReadChunkBytes);
                chunkOk = true;
                break;
            }
            Sleep(10);
        }

        if (!chunkOk) {
            CloseHandle(h);
            wchar_t msg[160];
            swprintf_s(msg, L"SPI EEPROM read failed at 0x%06X (%s)", addr, FormatWin32Error(lastErr).c_str());
            outErr = msg;
            return false;
        }

        if (progressCb) {
            progressCb(addr + kSpiReadChunkBytes, kEepromImageSize);
        }
    }

    CloseHandle(h);
    return true;
}

bool ComputeSha256Hex(const uint8_t* data, size_t size, std::string& outHexLower, std::wstring& outErr) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    NTSTATUS status = BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (status < 0) {
        outErr = L"BCryptOpenAlgorithmProvider(SHA256) failed.";
        return false;
    }

    DWORD objLen = 0;
    DWORD cbData = 0;
    status = BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cbData, 0);
    if (status < 0) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        outErr = L"BCryptGetProperty(OBJECT_LENGTH) failed.";
        return false;
    }

    std::vector<uint8_t> hashObj(objLen);
    status = BCryptCreateHash(hAlg, &hHash, hashObj.data(), objLen, nullptr, 0, 0);
    if (status < 0) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        outErr = L"BCryptCreateHash failed.";
        return false;
    }

    status = BCryptHashData(hHash, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0);
    uint8_t digest[32] = {};
    if (status >= 0) {
        status = BCryptFinishHash(hHash, digest, sizeof(digest), 0);
    }

    BCryptDestroyHash(hHash);
    BCryptCloseAlgorithmProvider(hAlg, 0);

    if (status < 0) {
        outErr = L"BCrypt SHA-256 computation failed.";
        return false;
    }

    static const char kHex[] = "0123456789abcdef";
    outHexLower.resize(64);
    for (int i = 0; i < 32; ++i) {
        outHexLower[static_cast<size_t>(i * 2)]     = kHex[(digest[i] >> 4) & 0xF];
        outHexLower[static_cast<size_t>(i * 2 + 1)] = kHex[digest[i] & 0xF];
    }
    return true;
}

bool StageEepromUpdateOnEsp(
    const EspVolumeInfo& esp,
    const std::vector<uint8_t>& liveImage2MB,
    const std::vector<uint8_t>& patchedImage2MB,
    std::wstring& outErr)
{
    if (!esp.found || esp.volumeRoot.empty()) {
        outErr = L"Active RPI5_ESP boot partition was not found.";
        return false;
    }
    if (patchedImage2MB.size() != kEepromImageSize || liveImage2MB.size() != kEepromImageSize) {
        outErr = L"EEPROM image size mismatch (expected 2 MB).";
        return false;
    }

    // Final hard safety check: RasPutWin SPI NVRAM + fTPM 2.0 region MUST be byte-identical.
    if (std::memcmp(
            liveImage2MB.data() + kRasPutWinNvramStart,
            patchedImage2MB.data() + kRasPutWinNvramStart,
            kEepromImageSize - kRasPutWinNvramStart) != 0)
    {
        outErr = L"Safety abort: RasPutWin SPI NVRAM/fTPM region differed from live SPI flash!";
        return false;
    }

    std::string sha256;
    if (!ComputeSha256Hex(patchedImage2MB.data(), patchedImage2MB.size(), sha256, outErr)) {
        return false;
    }

    // Ensure timestamp is strictly newer than the live image's updatetime so self-update triggers.
    EepromImageInfo liveInfo = ParseEepromImage(liveImage2MB.data(), liveImage2MB.size());
    uint64_t nowUtc = static_cast<uint64_t>(_time64(nullptr));
    if (liveInfo.valid && nowUtc <= static_cast<uint64_t>(liveInfo.updateTimestamp)) {
        nowUtc = static_cast<uint64_t>(liveInfo.updateTimestamp) + 60ULL;
    }

    std::string sigText = FormatPieepromSig(sha256, nowUtc);

    // Save a live backup on ESP before staging (first time or updated snapshot).
    const std::wstring bakPath = esp.volumeRoot + L"pieeprom.live.bak";
    const std::wstring updPath = esp.volumeRoot + L"pieeprom.upd";
    const std::wstring sigPath = esp.volumeRoot + L"pieeprom.sig";

    if (!WriteAllBytesAtomic(bakPath, liveImage2MB.data(), liveImage2MB.size(), outErr)) {
        return false;
    }
    if (!WriteAllBytesAtomic(updPath, patchedImage2MB.data(), patchedImage2MB.size(), outErr)) {
        return false;
    }
    if (!WriteAllBytesAtomic(sigPath, sigText.data(), sigText.size(), outErr)) {
        DeleteFileW(updPath.c_str());
        return false;
    }
    return true;
}

} // namespace rpw
