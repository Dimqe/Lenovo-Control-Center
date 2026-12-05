# LegionSensorBridge — MPL-2.0 & RS-01 Notice

- **Status:** Opt-In installation and activation are **BLOCKED** pending Research Spike `RS-01` (`UNVERIFIED` in `DEPENDENCIES.md`).
- **Isolation:** `legion-sensor-bridge.exe` is an optional, standalone `.NET 8` Windows Service (`Manual`/`DemandStart`), **never installed or started by default**.
- **License (MPL-2.0):** Uses `LibreHardwareMonitorLib` under the Mozilla Public License 2.0. When distributed alongside Legion Control Center (`legion-ui.exe` remains a separate Larger Work under MPL-2.0 §3.3), the full MPL-2.0 license text, notices, and corresponding source availability for `LibreHardwareMonitorLib` and any modified MPL-2.0 files must be shipped.
- **Security / Compatibility Warnings:** Kernel-mode hardware drivers (`PawnIO` / `WinRing0`) may conflict with Windows 11 HVCI (Memory Integrity), Windows Defender, or kernel-level anti-cheats. Do not unlock Opt-In until `RS-01` verifies a safe driver configuration.
