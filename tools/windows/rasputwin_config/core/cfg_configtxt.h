/*
 * RasPutWin Config - ESP config.txt Comment-Preserving Parser & Writer (Portable C++17)
 *
 * Manages VideoCore VII pre-boot directives on the active RPI5_ESP partition
 * without disturbing comments, blank lines, or RasPutWin boot directives.
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#ifndef RASPUTWIN_CFG_CONFIGTXT_H
#define RASPUTWIN_CFG_CONFIGTXT_H

#include <string>

namespace rpw {

struct EspConfigTxtSettings {
    std::string rawText;
    bool        usbMaxCurrentEnable = true;   // usb_max_current_enable=1
    bool        hasUsbMaxCurrent    = false;
    bool        disableOverscan     = true;   // disable_overscan=1
    bool        hasDisableOverscan  = false;
    bool        enableUart          = true;   // enable_uart=1
    bool        hasEnableUart       = false;
    bool        uart2ndStage        = true;   // uart_2ndstage=1
    bool        hasUart2ndStage     = false;

    // Optional Raspberry Pi 5 CPU/GPU clock profile directives (0 = unset / 2400 MHz stock default).
    // Supports both passive-cooling underclocking (e.g. 1500/1800/2000 MHz) and overclocking.
    // Never modifies force_turbo so no irreversible OTP fuses are burned.
    int         armFreqMhz          = 0;      // arm_freq=<MHz> (default 2400)
    bool        hasArmFreq          = false;
    int         gpuFreqMhz          = 0;      // gpu_freq=<MHz> (stock 800-910)
    bool        hasGpuFreq          = false;
    int         overVoltageDeltaUv  = 0;      // over_voltage_delta=<uV>
    bool        hasOverVoltageDelta = false;
};

EspConfigTxtSettings ParseConfigTxt(const std::string& text);

// Applies updated values to rawText while preserving all comments, formatting,
// and non-managed directives (armstub, device_tree_address, force_turbo, etc.).
std::string RenderConfigTxt(const EspConfigTxtSettings& settings);

} // namespace rpw

#endif // RASPUTWIN_CFG_CONFIGTXT_H
