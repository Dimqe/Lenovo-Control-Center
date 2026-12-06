# Legion Control Center v1.0.0 (Portable Windows 11 x64)

## Overview
Legion Control Center is a native C++20 / Qt 6.12.1 LTS Windows 11 system monitoring, optimization, app launcher, automation, and gaming utility designed around least-privilege security and zero bloat.

## Running
- Launch `legion-ui.exe` as a Standard User (`asInvoker`).
- `legion-helper.exe` is invoked only on-demand with Windows UAC elevation (`requireAdministrator`) for allowlisted administrative operations (such as `HKLM` startup management, `%SystemRoot%\Temp` cleanup, or elevated process actions).
- To run a quick headless startup/shutdown smoke check: `legion-ui.exe --smoke-exit` (exits with code `0`).

## Optional Hardware & Telemetry Integrations
- **NVIDIA GPU Telemetry:** Dynamically loads `nvml.dll` from `System32` when an NVIDIA driver is present (zero bundled proprietary DLLs).
- **PresentMon FPS/Frametime:** Optionally loads `PresentMonAPI2.dll` when Intel PresentMon is installed and the user belongs to `Performance Log Users` (`S-1-5-32-559`). When unavailable, Gaming Session Analytics degrades cleanly to `Unavailable` (`--`) while continuing to record playtime, profiles, and CPU/GPU/RAM telemetry.
- **Tier-1 Sensor Bridge:** Excluded from the default release bundle (opt-in only; zero kernel drivers installed).

## Licensing & Qt LGPLv3 Relinking
- See `LICENSE`, `EULA.txt`, and `THIRD-PARTY-NOTICES.txt` included in this folder.
- All Qt 6.12.1 LTS libraries are dynamically linked as separate `.dll` files in compliance with LGPLv3.
