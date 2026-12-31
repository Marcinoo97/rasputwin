# Security Policy

## Supported Versions

RasPutWin follows a rolling release model (`vYYYY.MM.DD-HHMM`). Only the latest release and the `main` branch receive security fixes.

| Version | Supported |
| :--- | :--- |
| Latest release / `main` | :white_check_mark: |
| Older releases | :x: |

## Reporting a Vulnerability

Please **do not** report security vulnerabilities through public GitHub Issues or Discussions.

Instead, report them privately using one of the following methods:

- **GitHub Private Vulnerability Reporting (preferred):** [Report a vulnerability](https://github.com/jay0lee/rasputwin/security/advisories/new)
- **Email:** Send details to `jay0lee@gmail.com` with `[RasPutWin Security]` in the subject line.

### What to Include

To help reproduce and fix the issue quickly, please include:

- The affected component (e.g., UEFI/EL3 firmware, fTPM, a specific Windows kernel/user-mode driver, or installer tooling)
- The RasPutWin release version or commit hash
- Steps to reproduce or a proof of concept
- Any potential impact you've identified

### What to Expect

RasPutWin is an independent community project maintained on a best-effort basis. You can generally expect:

- An initial acknowledgment within a few days
- Updates as the issue is investigated and a fix is developed
- Coordinated public disclosure once a patched release is available

## Scope Notes

- Vulnerabilities in **Windows 11 itself** should be reported to the [Microsoft Security Response Center (MSRC)](https://msrc.microsoft.com/).
- Vulnerabilities in **upstream Raspberry Pi firmware or hardware** should be reported to [Raspberry Pi Ltd](https://www.raspberrypi.com/security/).
