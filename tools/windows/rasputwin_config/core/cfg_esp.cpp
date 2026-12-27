/*
 * RasPutWin Config - Active EFI System Partition (RPI5_ESP) Locator & config.txt I/O
 *
 * Locates the active Windows system disk's FAT32 EFI System Partition directly by
 * volume GUID path (\\?\Volume{...}\) so no persistent drive letter needs to be assigned.
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "cfg_common.h"

#include <guiddef.h>
#include <cstdio>

namespace rpw {

namespace {

// GPT EFI System Partition Type GUID: C12A7328-F81F-11D2-BA4B-00A0C93EC93B
static const GUID kGptEfiSystemPartitionGuid = {
    0xC12A7328UL, 0xF81FU, 0x11D2U, { 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B }
};

bool FileExists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

bool GetSystemDiskNumber(DWORD& outDiskNumber) {
    wchar_t winDir[MAX_PATH] = {};
    if (GetWindowsDirectoryW(winDir, MAX_PATH) == 0) {
        return false;
    }
    wchar_t volPath[16];
    swprintf_s(volPath, L"\\\\.\\%c:", winDir[0]);

    HANDLE h = CreateFileW(volPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }

    VOLUME_DISK_EXTENTS extents = {};
    DWORD bytes = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &extents, sizeof(extents), &bytes, nullptr);
    CloseHandle(h);

    if (!ok || extents.NumberOfDiskExtents == 0) {
        return false;
    }
    outDiskNumber = extents.Extents[0].DiskNumber;
    return true;
}

bool ReadTextFile(const std::wstring& path, std::string& outText, std::wstring& outErr) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        outErr = L"Cannot open " + path + L": " + FormatWin32Error(GetLastError());
        return false;
    }

    LARGE_INTEGER sz = {};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || sz.QuadPart > (1024LL * 1024LL)) {
        CloseHandle(h);
        outErr = L"Invalid config.txt file size.";
        return false;
    }

    outText.resize(static_cast<size_t>(sz.QuadPart));
    if (sz.QuadPart > 0) {
        DWORD readBytes = 0;
        if (!ReadFile(h, &outText[0], static_cast<DWORD>(sz.QuadPart), &readBytes, nullptr) ||
            readBytes != static_cast<DWORD>(sz.QuadPart))
        {
            DWORD err = GetLastError();
            CloseHandle(h);
            outErr = L"Failed reading " + path + L": " + FormatWin32Error(err);
            return false;
        }
    }

    CloseHandle(h);
    return true;
}

} // namespace

EspVolumeInfo FindActiveEspVolume() {
    EspVolumeInfo best;
    DWORD sysDisk = 0xFFFFFFFFUL;
    const bool hasSysDisk = GetSystemDiskNumber(sysDisk);

    wchar_t volName[MAX_PATH] = {};
    HANDLE hFind = FindFirstVolumeW(volName, MAX_PATH);
    if (hFind == INVALID_HANDLE_VALUE) {
        best.error = L"FindFirstVolumeW failed: " + FormatWin32Error(GetLastError());
        return best;
    }

    int bestScore = -1;

    do {
        std::wstring root(volName);
        if (root.empty()) {
            continue;
        }
        std::wstring devicePath = root;
        if (devicePath.back() == L'\\') {
            devicePath.pop_back();
        }

        HANDLE hVol = CreateFileW(devicePath.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (hVol == INVALID_HANDLE_VALUE) {
            continue;
        }

        PARTITION_INFORMATION_EX partInfo = {};
        VOLUME_DISK_EXTENTS extents = {};
        DWORD bytes = 0;
        bool isEsp = false;
        DWORD diskNum = 0;
        DWORD partNum = 0;

        if (DeviceIoControl(hVol, IOCTL_DISK_GET_PARTITION_INFO_EX, nullptr, 0, &partInfo, sizeof(partInfo), &bytes, nullptr)) {
            if (partInfo.PartitionStyle == PARTITION_STYLE_GPT &&
                IsEqualGUID(partInfo.Gpt.PartitionType, kGptEfiSystemPartitionGuid))
            {
                isEsp = true;
                partNum = partInfo.PartitionNumber;
            }
        }
        if (DeviceIoControl(hVol, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &extents, sizeof(extents), &bytes, nullptr) &&
            extents.NumberOfDiskExtents > 0)
        {
            diskNum = extents.Extents[0].DiskNumber;
        }
        CloseHandle(hVol);

        const bool hasRpiEfi    = FileExists(root + L"RPI_EFI.fd");
        const bool hasConfigTxt = FileExists(root + L"config.txt");
        if (!isEsp && !hasRpiEfi) {
            continue;
        }

        int score = 0;
        if (isEsp) score += 10;
        if (hasRpiEfi) score += 20;
        if (hasConfigTxt) score += 10;
        if (hasSysDisk && diskNum == sysDisk) score += 50;

        if (score > bestScore) {
            bestScore            = score;
            best.found           = true;
            best.volumeRoot      = root;
            best.diskNumber      = diskNum;
            best.partitionNumber = partNum;
            best.hasRpiEfi       = hasRpiEfi;
            best.hasConfigTxt    = hasConfigTxt;
            best.hasStagedEeprom = FileExists(root + L"pieeprom.upd") && FileExists(root + L"pieeprom.sig");
        }
    } while (FindNextVolumeW(hFind, volName, MAX_PATH));

    FindVolumeClose(hFind);

    if (!best.found) {
        best.error = L"No EFI System Partition with RPI_EFI.fd / config.txt found.";
    }
    return best;
}

bool LoadEspConfigTxt(const EspVolumeInfo& esp, EspConfigTxtSettings& outCfg, std::wstring& outErr) {
    if (!esp.found) {
        outErr = esp.error.empty() ? L"Active ESP volume not found." : esp.error;
        return false;
    }

    std::string raw;
    if (!ReadTextFile(esp.volumeRoot + L"config.txt", raw, outErr)) {
        return false;
    }
    outCfg = ParseConfigTxt(raw);
    return true;
}

bool SaveEspConfigTxt(const EspVolumeInfo& esp, const EspConfigTxtSettings& cfg, std::wstring& outErr) {
    if (!esp.found) {
        outErr = L"Active ESP volume not found.";
        return false;
    }

    const std::wstring cfgPath = esp.volumeRoot + L"config.txt";
    const std::wstring bakPath = esp.volumeRoot + L"config.txt.bak";
    const std::wstring tmpPath = esp.volumeRoot + L"config.txt.tmp";

    if (FileExists(cfgPath)) {
        CopyFileW(cfgPath.c_str(), bakPath.c_str(), FALSE);
    }

    std::string rendered = RenderConfigTxt(cfg);

    HANDLE h = CreateFileW(
        tmpPath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        outErr = L"Cannot create temporary config.txt: " + FormatWin32Error(GetLastError());
        return false;
    }

    DWORD written = 0;
    BOOL ok = WriteFile(h, rendered.data(), static_cast<DWORD>(rendered.size()), &written, nullptr);
    DWORD err = GetLastError();
    FlushFileBuffers(h);
    CloseHandle(h);

    if (!ok || written != static_cast<DWORD>(rendered.size())) {
        DeleteFileW(tmpPath.c_str());
        outErr = L"Failed writing temporary config.txt: " + FormatWin32Error(err);
        return false;
    }

    if (!MoveFileExW(tmpPath.c_str(), cfgPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        err = GetLastError();
        DeleteFileW(tmpPath.c_str());
        outErr = L"Failed replacing config.txt: " + FormatWin32Error(err);
        return false;
    }
    return true;
}

} // namespace rpw
