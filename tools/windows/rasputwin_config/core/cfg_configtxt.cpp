/*
 * RasPutWin Config - ESP config.txt Comment-Preserving Parser & Writer (Portable C++17)
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#include "cfg_configtxt.h"

#include <cctype>
#include <sstream>
#include <vector>

namespace rpw {

namespace {

std::string Trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) {
        ++a;
    }
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) {
        --b;
    }
    return s.substr(a, b - a);
}

std::string StripInlineComment(const std::string& s) {
    size_t hash = s.find('#');
    return (hash == std::string::npos) ? s : s.substr(0, hash);
}

bool ParseBool01(const std::string& val, bool& out) {
    std::string t = Trim(val);
    if (t == "1" || t == "true" || t == "on") {
        out = true;
        return true;
    }
    if (t == "0" || t == "false" || t == "off") {
        out = false;
        return true;
    }
    return false;
}

bool ParseInt(const std::string& val, int& out) {
    std::string t = Trim(val);
    if (t.empty()) {
        return false;
    }
    try {
        size_t pos = 0;
        int parsed = std::stoi(t, &pos, 10);
        if (pos != t.size()) {
            return false;
        }
        out = parsed;
        return true;
    } catch (...) {
        return false;
    }
}

bool IsApplicableSection(const std::string& section) {
    return section.empty() || section == "[all]" || section == "[pi5]";
}

} // namespace

EspConfigTxtSettings ParseConfigTxt(const std::string& text) {
    EspConfigTxtSettings cfg;
    cfg.rawText = text;

    std::istringstream iss(text);
    std::string line;
    std::string currentSection;

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::string code = Trim(StripInlineComment(line));
        if (code.empty()) {
            continue;
        }
        if (code.front() == '[' && code.back() == ']') {
            currentSection = code;
            for (char& c : currentSection) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            continue;
        }
        if (!IsApplicableSection(currentSection)) {
            continue;
        }

        size_t eq = code.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string key = Trim(code.substr(0, eq));
        std::string val = Trim(code.substr(eq + 1));

        bool bVal = false;
        int  iVal = 0;
        if (key == "usb_max_current_enable" && ParseBool01(val, bVal)) {
            cfg.usbMaxCurrentEnable = bVal;
            cfg.hasUsbMaxCurrent = true;
        } else if (key == "disable_overscan" && ParseBool01(val, bVal)) {
            cfg.disableOverscan = bVal;
            cfg.hasDisableOverscan = true;
        } else if (key == "enable_uart" && ParseBool01(val, bVal)) {
            cfg.enableUart = bVal;
            cfg.hasEnableUart = true;
        } else if (key == "uart_2ndstage" && ParseBool01(val, bVal)) {
            cfg.uart2ndStage = bVal;
            cfg.hasUart2ndStage = true;
        } else if (key == "arm_freq" && ParseInt(val, iVal) && iVal > 0) {
            cfg.armFreqMhz = iVal;
            cfg.hasArmFreq = true;
        } else if (key == "gpu_freq" && ParseInt(val, iVal) && iVal > 0) {
            cfg.gpuFreqMhz = iVal;
            cfg.hasGpuFreq = true;
        } else if (key == "over_voltage_delta" && ParseInt(val, iVal)) {
            cfg.overVoltageDeltaUv = iVal;
            cfg.hasOverVoltageDelta = true;
        }
    }

    return cfg;
}

std::string RenderConfigTxt(const EspConfigTxtSettings& settings) {
    const bool useCrLf = (settings.rawText.find("\r\n") != std::string::npos);
    const std::string eol = useCrLf ? "\r\n" : "\n";

    bool wroteUsb      = false;
    bool wroteOverscan = false;
    bool wroteUart     = false;
    bool wroteUart2    = false;
    bool wroteArmFreq  = false;
    bool wroteGpuFreq  = false;
    bool wroteOverVolt = false;

    std::vector<std::string> outLines;
    std::istringstream iss(settings.rawText);
    std::string line;
    std::string currentSection;

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::string code = Trim(StripInlineComment(line));
        if (!code.empty() && code.front() == '[' && code.back() == ']') {
            currentSection = code;
            for (char& c : currentSection) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            outLines.push_back(line);
            continue;
        }

        if (IsApplicableSection(currentSection)) {
            size_t eq = code.find('=');
            if (eq != std::string::npos) {
                std::string key = Trim(code.substr(0, eq));
                if (key == "usb_max_current_enable") {
                    if (!wroteUsb) {
                        outLines.push_back(std::string("usb_max_current_enable=") + (settings.usbMaxCurrentEnable ? "1" : "0"));
                        wroteUsb = true;
                    }
                    continue;
                }
                if (key == "disable_overscan") {
                    if (!wroteOverscan) {
                        outLines.push_back(std::string("disable_overscan=") + (settings.disableOverscan ? "1" : "0"));
                        wroteOverscan = true;
                    }
                    continue;
                }
                if (key == "enable_uart") {
                    if (!wroteUart) {
                        outLines.push_back(std::string("enable_uart=") + (settings.enableUart ? "1" : "0"));
                        wroteUart = true;
                    }
                    continue;
                }
                if (key == "uart_2ndstage") {
                    if (!wroteUart2) {
                        outLines.push_back(std::string("uart_2ndstage=") + (settings.uart2ndStage ? "1" : "0"));
                        wroteUart2 = true;
                    }
                    continue;
                }
                if (key == "arm_freq") {
                    if (settings.armFreqMhz > 0 && !wroteArmFreq) {
                        outLines.push_back("arm_freq=" + std::to_string(settings.armFreqMhz));
                        wroteArmFreq = true;
                    }
                    continue;
                }
                if (key == "gpu_freq") {
                    if (settings.gpuFreqMhz > 0 && !wroteGpuFreq) {
                        outLines.push_back("gpu_freq=" + std::to_string(settings.gpuFreqMhz));
                        wroteGpuFreq = true;
                    }
                    continue;
                }
                if (key == "over_voltage_delta") {
                    if (settings.overVoltageDeltaUv != 0 && !wroteOverVolt) {
                        outLines.push_back("over_voltage_delta=" + std::to_string(settings.overVoltageDeltaUv));
                        wroteOverVolt = true;
                    }
                    continue;
                }
            }
        }

        outLines.push_back(line);
    }

    if (!wroteUsb) {
        outLines.push_back(std::string("usb_max_current_enable=") + (settings.usbMaxCurrentEnable ? "1" : "0"));
    }
    if (!wroteOverscan) {
        outLines.push_back(std::string("disable_overscan=") + (settings.disableOverscan ? "1" : "0"));
    }
    if (!wroteUart) {
        outLines.push_back(std::string("enable_uart=") + (settings.enableUart ? "1" : "0"));
    }
    if (!wroteUart2) {
        outLines.push_back(std::string("uart_2ndstage=") + (settings.uart2ndStage ? "1" : "0"));
    }
    if (settings.armFreqMhz > 0 && !wroteArmFreq) {
        outLines.push_back("arm_freq=" + std::to_string(settings.armFreqMhz));
    }
    if (settings.gpuFreqMhz > 0 && !wroteGpuFreq) {
        outLines.push_back("gpu_freq=" + std::to_string(settings.gpuFreqMhz));
    }
    if (settings.overVoltageDeltaUv != 0 && !wroteOverVolt) {
        outLines.push_back("over_voltage_delta=" + std::to_string(settings.overVoltageDeltaUv));
    }

    std::string result;
    for (const auto& l : outLines) {
        result += l;
        result += eol;
    }
    return result;
}

} // namespace rpw
