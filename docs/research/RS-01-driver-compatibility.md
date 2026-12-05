# RS-01 — Дослідження сумісності драйверів LibreHardwareMonitor (`PawnIO` vs `WinRing0`) у Windows 11

- **Дата дослідження:** `2026-12-05`
- **Загальний статус `RS-01`:** **`UNVERIFIED`** *(Opt-In встановлення/запуск `LegionSensorBridge` у `LCC-014` залишаються заблокованими)*
- **Обмеження виконання:** Дослідження проведено виключно за першоджерелами та документацією. Жодні драйвери не встановлювалися, HVCI / Memory Integrity / Defender / Vulnerable Driver Blocklist не змінювалися, код Opt-In не розблоковувався.

---

## 1. Підсумкові статуси драйверів

| Драйвер | Статус | Коротке обґрунтування |
|---|---|---|
| **`WinRing0`** (`WinRing0.sys` / `WinRing0x64.sys`) | **`VERIFIED INCOMPATIBLE`** | Непідтримуваний legacy Ring-0 драйвер із підтвердженою критичною вразливістю LPE/BYOVD (`CVE-2020-14979`); активно блокується Microsoft Defender, Microsoft Vulnerable Driver Blocklist (HVCI), Riot Vanguard, EAC, BattlEye та FACEIT AC; видалений із LibreHardwareMonitor `0.9.5`/`0.9.6`. **Категорично заборонений у Legion Control Center.** |
| **`PawnIO`** (`PawnIO.sys` + `PawnIOLib.dll`) | **`UNVERIFIED`** | Активно підтримувана заміна WinRing0 у LibreHardwareMonitor `0.9.5`/`0.9.6` із підписом Microsoft та пісочницею байткоду. Проте є **підтверджені блокування FACEIT Anti-Cheat**, відсутні офіційні підтвердження від Riot/EAC/BattlEye, є додаткові ліцензійні вимоги **GPL-2.0-or-later** (понад MPL-2.0), а жива сумісність із Win11 HVCI не перевірялася на цільовому залізі. |

---

## 2. Детальний аналіз за напрямами

### 2.1. PawnIO та актуальний LibreHardwareMonitor
1. **Стан розробки та інтеграція в LibreHardwareMonitor:**
   - **Підтверджено:** У серпні–вересні 2025 року `LibreHardwareMonitor` перейшов із `WinRing0` на `PawnIO` (релізи **`0.9.5` / `0.9.6`**; попередній реліз `0.9.4` ще використовував `WinRing0`).
   - **Джерела:**
     - `LibreHardwareMonitor/LibreHardwareMonitor` (GitHub, 2025–2026): https://github.com/LibreHardwareMonitor/LibreHardwareMonitor/releases — міграція з WinRing0 на PawnIO у версіях `0.9.5` / `0.9.6`, трекінг інтеграції (PR #1777, Issues #1895, #2149, #2483).
     - Офіційний сайт і репозиторії PawnIO (`namazso`, 2025–2026): https://pawnio.eu/, https://github.com/namazso/PawnIO, https://github.com/namazso/PawnIO.Modules — універсальний драйвер ядра, що виконує обмежені підписані модулі байткоду мовою Pawn замість відкритого довільного Ring-0 доступу.
2. **Підпис драйвера, привілеї та ліцензія:**
   - **Підтверджено:** Офіційна збірка `PawnIO.sys` має цифровий підпис через конвеєр підпису драйверів Microsoft (Attestation/WHQL), що дозволяє завантаження при увімкненому DSE без `TESTSIGNING`. Встановлення драйвера вимагає прав **Administrator (UAC)**.
   - **Ліцензійний ризик (підтверджено):** Ядро `namazso/PawnIO` ліцензовано під **`GPL-2.0-or-later`** (зі спеціальним винятком для взаємодії через IOCTL та окремою комерційною ліцензією від автора). Пряме вбудовування бінарника/інсталятора `PawnIO` в інсталятор LCC вимагає окремого юридичного аудиту GPLv2 (на додачу до MPL-2.0 для `LibreHardwareMonitorLib`), або зовнішнього ручного встановлення користувачем.
   - **Джерело:** https://github.com/namazso/PawnIO (`LICENSE` / README, 2025–2026).
3. **Сумісність із Windows 11 та HVCI / Memory Integrity:**
   - **Частково підтверджено / потребує тесту:** Архітектура PawnIO спроєктована для сучасних Windows 10/11 без довільного R/W у пам'ять ядра, що суттєво зменшує конфлікти з Microsoft Defender. Водночас у трекері GitHub фіксувалися окремі проблеми встановлення на специфічних збірках Windows (напр. LTSC) та випадки блокування у жорстких hypervisor/anti-cheat конфігураціях.
   - **Зауваження до каркасу `LCC-014`:** У `services/sensor-bridge/LegionSensorBridge.csproj` наразі вказано `LibreHardwareMonitorLib 0.9.4`, яка ще опиралася на WinRing0; перед будь-яким майбутнім тестуванням у лабораторії версію потрібно підняти щонайменше до **`0.9.6+`** (PawnIO).

### 2.2. WinRing0
1. **Стан підтримки та вразливості:**
   - **Підтверджено:** `WinRing0` (`WinRing0.sys` / `WinRing0x64.sys`) — застарілий, непідтримуваний драйвер ядра без сучасного WHQL-підпису. Містить підтверджену вразливість високої критичності **`CVE-2020-14979`** (Local Privilege Escalation через довільне читання/запис MSR, I/O-портів і фізичної пам'яті з непривілейованих процесів; класичний вектор **BYOVD**).
   - **Джерело:** NVD / NIST (`CVE-2020-14979`, опубліковано 2020, актуально у 2025–2026): https://nvd.nist.gov/vuln/detail/CVE-2020-14979.
2. **Реакція Microsoft Defender та Windows Security:**
   - **Підтверджено:** Протягом 2025–2026 років Microsoft Defender масово й стабільно детектує та переміщує в карантин `WinRing0` як **`VulnerableDriver:WinNT/Winring0`** (також фіксувалися `HackTool:Win32/Winring0` і `Trojan:Win32/Vigorf.A`).
   - **Джерело:** Microsoft Security Intelligence / Microsoft Support (2025): https://www.microsoft.com/en-us/wdsi/threats (записи `VulnerableDriver:WinNT/Winring0`).
3. **Використання у LibreHardwareMonitor:**
   - **Підтверджено:** Актуальні версії `LibreHardwareMonitor` (`0.9.5` / `0.9.6+`) **відмовилися від `WinRing0`** на користь `PawnIO`.

### 2.3. Windows 11: HVCI, Vulnerable Driver Blocklist та Code Integrity
- **Підтверджено (Microsoft Learn):**
  - **HVCI (Hypervisor-protected Code Integrity / Memory Integrity)** ізолює перевірку цілісності коду ядра через VBS і блокує непідписаний або несумісний kernel-код.
  - **Microsoft Vulnerable Driver Blocklist** автоматично активується на Windows 11 при увімкненому HVCI / Memory Integrity (або через Core Isolation) та блокує завантаження відомих вразливих підписаних драйверів, включно з **`WinRing0`**.
  - Будь-яке рішення, що вимагає від користувача вимикати HVCI, Memory Integrity або Vulnerable Driver Blocklist, прямо суперечить моделі безпеки Legion Control Center (`SECURITY.md`) і є неприйнятним.
- **Джерела:**
  - Microsoft Learn — *Microsoft recommended driver block rules* (оновлено 2025–2026): https://learn.microsoft.com/en-us/windows/security/application-security/application-control/app-control-for-business/design/microsoft-recommended-driver-block-rules
  - Microsoft Learn — *Memory integrity and VBS enablement* (2025–2026): https://learn.microsoft.com/en-us/windows-hardware/design/device-experiences/oem-hvci-enablement

### 2.4. Античіти (підтверджені факти vs непідтверджене)
| Античіт | `WinRing0` | `PawnIO` | Доказова база |
|---|---|---|---|
| **FACEIT Anti-Cheat** | **Блокується** (підтверджено) | **Підтверджений конфлікт / блокування** (`forbidden driver` для `PawnIO.sys`) | Численні підтверджені звіти 2025–2026 у `namazso/PawnIO.Setup`, `Rem0o/FanControl.Releases` та спільноті CS2/FACEIT через політику блокування сертифіката/скриптового IO-драйвера. |
| **Riot Vanguard** | **Блокується** (підтверджено, BYOVD `CVE-2020-14979`) | **Непідтверджено офіційно** (повідомлення користувачів переважно без миттєвих банів, але без офіційної гарантії Riot) | Офіційний публічний allowlist від Riot Games відсутній; Vanguard може змінити правила блокування будь-коли. |
| **Easy Anti-Cheat (EAC)** | **Блокується** (підтверджено) | **Непідтверджено офіційно** (окремі звіти про стабільну роботу, але без офіційної заяви Epic/EAC) | Немає офіційної документації EAC щодо `PawnIO.sys`. |
| **BattlEye** | **Блокується** (підтверджено) | **Непідтверджено офіційно** (немає офіційної заяви BattlEye) | Немає офіційної документації BattlEye щодо `PawnIO.sys`. |

---

## 3. Що підтверджено, що невідомо та які ризики залишаються

### 3.1. Підтверджено першоджерелами
1. `WinRing0` має `CVE-2020-14979`, блокується Microsoft Defender, Vulnerable Driver Blocklist (Win11 HVCI) і сучасними kernel-античітами, та вже видалений із актуального LibreHardwareMonitor (`0.9.5`/`0.9.6`).
2. `PawnIO` є актуальним драйвером LibreHardwareMonitor (`0.9.5`/`0.9.6`), має підпис Microsoft і пісочницю байткоду, але ліцензований під `GPL-2.0-or-later` (вимагає окремого ліцензійного рішення при дистрибуції).
3. `FACEIT Anti-Cheat` підтверджено блокує `PawnIO.sys` як заборонений драйвер у 2025–2026 роках.

### 3.2. Залишається невідомим
1. Фактична поведінка `PawnIO.sys` (останньої підписаної версії) + `LibreHardwareMonitorLib 0.9.6+` на Windows 11 24H2/25H2 з увімкненими **HVCI (Memory Integrity)** + **Microsoft Vulnerable Driver Blocklist** + **Windows Defender** на цільових ноутбуках Lenovo Legion (зокрема доступність EC-вентиляторів і CPU package temp).
2. Офіційна довгострокова позиція Riot Vanguard, EAC і BattlEye щодо `PawnIO.sys` (ризик раптового додавання до blocklist після оновлення античіта).
3. Юридична схема дистрибуції `PawnIO` (`GPL-2.0-or-later`): чи допустиме лише зовнішнє встановлення користувачем (без бандлінгу інсталятора в LCC), чи потрібна комерційна ліцензія.

### 3.3. Ризики, що залишаються
- **Ігровий ризик:** Користувачі FACEIT (та потенційно інших kernel-античітів) не зможуть запускати античіт при завантаженому `PawnIO.sys` — обов’язкове чесне попередження та простий 1-клік `Uninstall` сервісу/драйвера.
- **Ризик безпеки:** Будь-який сторонній kernel-mode драйвер розширює поверхню атаки ядра (навіть пісочниця PawnIO залежить від якості аудиту її інтерпретатора та підписаних модулів).
- **Ліцензійний ризик:** Порушення GPL-2.0 при необережному бандлінгу `PawnIO` або MPL-2.0 при постачанні `LibreHardwareMonitorLib` без повних повідомлень і CCS.

---

## 4. Чеклист верифікації на реальному обладнанні (для майбутнього закриття `RS-01`)

Перед тим як розглядати переведення `RS-01` у `VERIFIED` та розблокування Opt-In у `LCC-014`, необхідно виконати на ізольованій тестовій машині (не на бойовому ПК користувача):
1. Встановити `.NET 8 LTS SDK`, оновити `services/sensor-bridge/LegionSensorBridge.csproj` з `0.9.4` до `LibreHardwareMonitorLib 0.9.6+` (без `WinRing0`) і зібрати `legion-sensor-bridge.exe`.
2. Перевірити роботу під **Windows 11 24H2+** із **увімкненими** `Memory Integrity (HVCI)`, `Microsoft Vulnerable Driver Blocklist` та `Microsoft Defender` (без додавання жодних виключень).
3. Перевірити, чи реально читаються CPU package temp, VRM і RPM вентиляторів на цільовому Lenovo Legion та іншому desktop ПК.
4. Перевірити запуск ігор із **Riot Vanguard**, **EAC**, **BattlEye** (та зафіксувати поведінку з **FACEIT AC** у попередженні Opt-In).
5. Затвердити юридичну схему постачання `PawnIO` (`GPL-2.0-or-later`: зовнішнє встановлення користувачем vs комерційна ліцензія) та повний пакет відповідності `MPL-2.0`.

> **Рішення на поточний момент:** `RS-01` залишається **`UNVERIFIED`**. Opt-In `install`/`start` для `LegionSensorBridge` у UI (`HardwarePage.qml`) та Helper (`SensorBridgeServiceHandler`) **залишається заблокованим**.
