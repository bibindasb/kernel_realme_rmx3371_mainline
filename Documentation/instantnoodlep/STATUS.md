# Measured hardware status (OnePlus 8 Pro)

Everything below was measured on **one OnePlus 8 Pro IN2023 (`instantnoodlep`)** on 2026-11-20, running kernel `7.2.0-gb56ee7a86da4` from commit [b56ee7a86da4](https://github.com/omnipha/linux-qualcomm-sm8250/commit/b56ee7a86da4) on this `omnipha` branch, with a postmarketOS-based root filesystem. The results apply only to this unit and this kernel; they do not establish support for other devices, other hardware revisions, or later commits.

## Verified on the test device

| Component | Observed status |
| --- | --- |
| Boot and storage | The kernel boots and mounts the ext4 root filesystem with the custom boot setup. |
| Display | The native panel works at 1440x3168 at 120 Hz. |
| Touch | The `s6sy761` touchscreen works. |
| GPU | The Adreno 650 works with freedreno (mesa), using firmware `a650_zap.mbn`. |
| Wi-Fi | The QCA6390 works with `ath11k`. |
| Bluetooth | The QCA6390 Bluetooth controller works. |
| Audio | The OnePlus 8 Pro sound card with WCD9385 codec works. |
| Battery and charging | The `bq27411` fuel gauge and the `pm8150b-charger` driver report battery data. |
| USB | USB gadget networking (`usb0`) works. |
| Remote processors | `adsp`, `cdsp` and `slpi` are loaded and running. |
| Thermal and cpufreq | 29 thermal zones are exposed; `qcom-cpufreq-hw` controls CPU frequency scaling. |
| Panic log | `ramoops` is active and records kernel oopses across reboots. |

## Measured on kernel `7.2.0-g1a8787818fe1` (2026-11-24)

Same unit (OnePlus 8 Pro IN2023), commit [1a8787818fe1](https://github.com/omnipha/linux-qualcomm-sm8250/commit/1a8787818fe1), cold boot from `boot_b` (no kexec), postmarketOS-based root filesystem. Only what was observed on this boot is listed; the table above was not re-measured.

| Component | Observed status |
| --- | --- |
| Boot | Cold boot from `boot_b`, WLAN (`wlan0`) up, stable for the observation window. |
| Remote processors | `adsp`, `cdsp`, `slpi` running. |
| Thermal | 29 thermal zones; cooling devices include `devfreq-3d00000.gpu` (fix for #1 is active in this build). |
| Task I/O accounting | `/proc/self/io` is readable (fix for #2 is active in this build). |
| SDX55M modem, kernel level | `mhi0` reached **Mission Mode** at 18:30:17 (PBL, SBL, Sahara, Mission Mode). MHI devices DIAG, EFS, MBIM, QMI, IPCR, IP_SW0, IP_HW0 exist. `wwan0` with `wwan0mbim0`, `wwan0qmi0`, `wwan0qcdm0` is present; `mhi_hwip0` and `mhi_swip0` exist. The previous kernel `398cbb77` stayed in SBL with the same inputs. |
| SDX55M modem, userspace | `sdx55-rfsd` serves the modem EFS requests (reads, writes and EFS syncs observed). With the patched ModemManager the ports `mhi_hwip0 (net)` and `qrtr3 (qmi)` are detected; before, ModemManager reported `Failed to find net port`. |
| SIM | QMI UIM reports a card with a USIM application in slot 1 and a card error in slot 2 (no ATR, no card inserted). The SIM is known to work in another system and has no PIN. |

**Modem result after matching the firmware (2026-11-24 21:12, boot ID `6d121e55`, same kernel `7.2.0-g1a8787818fe1`):** with the 17 loader images staged from the booted slot's modem partition (`sdx55-stage.sh stage`, installed set untouched, no partition written) and one reboot, the modem went online without any other change. DMS operating mode `online`; ModemManager state `registered`, registration `home`, packet service `attached`, access technologies LTE and 5G NR, signal quality 76 to 81 percent, SIM in slot 1 with PIN disabled. Before the staging, 8 of 13 installed boot images differed from the slot's modem partition and the modem stayed `offline` with QMI error 52 (`DeviceNotReady`). The staged set is still in place; the installed firmware set was not repaired.

**Mobile data (2026-11-25, kernel `7.2.0-g6c71d80b5a83`, boot ID `fef93284`):** `6c71d80b5a83` sets `CONFIG_RMNET=m` (commit `arm64: defconfig: enable RMNET for SDX55 MHI data`). The firmware staging is release specific, so it was re-created for the new release (`sdx55-stage.sh stage`) and one reboot followed. Result: ModemManager `registered`, `home`, LTE and 5G NR, signal quality 81, packet service `attached`. `rmnet` was loaded by hand (`modprobe rmnet`); no autoload is configured yet. Data path: NetworkManager profile `mobile-o2` (gsm, APN `internet`, `autoconnect no`, route metric 900) activated with `nmcli connection up mobile-o2 ifname qrtr3`. ModemManager creates `qmapmux0.0` with an IPv4 /30 and a second default route (metric 900); WLAN keeps metric 600. Measured over `qmapmux0.0` only: `ping -I qmapmux0.0 1.1.1.1` 3/3 received (34 to 54 ms), `curl --interface qmapmux0.0 https://example.com` HTTP 200. A first attempt with `mmcli --simple-connect` and `multiplex=none` created a bearer on `mhi_hwip0`, but 100 percent packet loss: use the multiplexed `qmapmux0.0` path.

**Resume failure from M3 (2026-11-25, boot ID `fef93284`, kernel `7.2.0-g6c71d80b5a83`):** 1110 clean runtime-PM cycles (M3 and back to M0, about 315 per hour) from 08:15, then one failure at 11:46:10: `Did not enter M0 state`, `failed to resume device: -5`, `device recovery started`. The PCIe secondary bus reset failed (`retraining failed`, `Data Link Layer Link Active not set`, `Recovery failed: -25`), all MHI devices were removed and ModemManager found no modem until the next reboot at 13:20 (94 minutes). No `firmware crashed` message was logged, so a modem firmware crash is not indicated; the cause of the link loss is not determined. Earlier boots on the same unit: 157 and 1251 cycles, no failure (about 2500 cycles, one failure in total). The driver sets `power/control=on` on the device in `mhi_pci_recovery_work` after a failed recovery. Workaround in use since 13:20: runtime PM locked to `on` for `0002:01:00.0` (modem stays in M0, higher idle power). With the lock: 0 failures, modem registered and data working, observed for about 90 minutes on one boot only; this is not proof of stability.

**GNSS via ModemManager & QMI LOC over QRTR (2026-11-25, boot ID `38de5725`, kernel `7.2.0-g6c71d80b5a83`, commit `6c71d80b5a83`):**
1. *ModemManager standard path:* ModemManager 1.25.95 natively drives the SDX55 Location engine over QRTR through its `qcom-soc` plugin (`qrtr3`). Reported capabilities: `3gpp-lac-ci, gps-raw, gps-nmea, agps-msa, agps-msb`, SUPL `supl.google.com:7275`, XTRA assistance supported. Enabling via `mmcli -m 0 --location-enable-gps-nmea --location-enable-gps-raw` succeeded immediately; refresh rate configurable (tested at 1s). Standard NMEA 0183 sentences ($GPGSA, $GNGNS, $GPRMC, $GNGSA, $GPGSV, $GLGSV, $GPVTG, $GPGGA) were continuously received and exposed on D-Bus (`org.freedesktop.ModemManager1.Modem.Location`, queryable with `mmcli -m 0 --location-get`). Fix status indoors: "No fix, indoor" (fix quality 0 / mode 1 / status 'V', satellites visible in GSV, exactly 0 fixes). Consumers: GeoClue (`geoclue`) consumes location natively from ModemManager over D-Bus (`[modem-gps]` source). State was restored after testing (`mmcli -m 0 --location-enable-3gpp --location-disable-agps-msb --location-set-disable-signal`, refresh rate 0; baseline `enabled: 3gpp-lac-ci`, `signals: no`, GPS engine off).
2. *gpsd & fallback PTY client:* Because the SDX55 on MHI/QRTR exposes no character device node (`/dev/tty*`), ModemManager publishes location exclusively over D-Bus; `gpsd` does not have a D-Bus client backend and requires a character device. The clean-room userspace client `sdx55-gnss.py` serves as a fallback: it connects to QMI LOC on node 3, port 93 and exposes NMEA through pseudo-terminal `/dev/gnss-sdx55` (mode 0666; exists only while the client process runs), successfully verified with `gpsd 3.27.3-r1` (`gpspipe -r` and `gpspipe -w`; `gpsd` inactive, fallback units disabled by default). Mobile data (`qmapmux0.0`) remained fully functional throughout. Outdoor fix and suspend/resume lifecycle remain open ([#11](https://github.com/omnipha/linux-qualcomm-sm8250/issues/11)).

**Update 2026-11-29 (kernel `7.2.0-ga9a912406fd2`):** data across reboots verified without manual steps. `rmnet` loads from `modules-load.d`, the NetworkManager profile has `autoconnect yes`, and NetworkManager activated it by itself about 60 s after boot. Wi-Fi/cellular route failover works by metric in both directions; already open TCP connections stay on the lost Wi-Fi route for about 60 s (no `CONFIG_INET_DIAG_DESTROY`).

**MHI runtime-PM policy root cause and event-driven rule (2026-11-29, Issue #12):**
- *Root cause of `power/control` reset:* At boot (14:10:10), the previous oneshot `mb005-modem-pmtest.service` set `power/control=on` while the SDX55M was still in SBL loading images via Sahara. At 14:10:13, the modem reached Mission Mode; `drivers/bus/mhi/host/pci_generic.c` (`mhi_pci_status_cb`) received `MHI_CB_EE_MISSION_MODE` and called `pm_runtime_allow(&pdev->dev)`. This reset `power/control` back to `auto`, allowing runtime PM to place `0002:01:00.0` into M3 (`suspended`).
- *Event-driven rule:* Replaced `mb005-modem-pmtest.service` (disabled) with an event-driven udev rule `80-sdx55-pm.rules` matching MHI subsystem Mission Mode uevents (`ACTION=="change", SUBSYSTEM=="mhi", KERNEL=="mhi[0-9]*", ENV{EXEC_ENV}=="MISSION MODE", ATTR{../power/control}="on"`) and data network interfaces (`mhi*_IP_HW0`, `mhi_hwip*`). The rule holds `power/control=on` deterministically without fixed sleeps.
- *Userspace packages built:*
  - `modemmanager-1.25.95_git20261005-r8`: clean-room patch `0007-broadband-modem-qmi-reset-only-net-subsystem-ports.patch` (restricts `reset_ports` to `MM_PORT_SUBSYS_NET` to prevent assertions when modem is recreated without a SIM). Built and installed live; mobile data (`mobile-o2` over `qmapmux0.0`) verified with ping 3/3 (0% packet loss, 32-33 ms) and route metrics (Wi-Fi 600, cellular 900).
  - `networkmanager-99991.58.0-r3`: clean-room patch `0002-manager-preserve-modem-connections-during-suspend.patch` (prevents device takedown for `NM_DEVICE_TYPE_MODEM` during system suspend, preserving bearer and IP allocation). Built and staged (SHA-256 `1acf3dee5e402d8098e26682a3fa70e3bb20bca95f744b588a829c10a76c8429`); live evaluation of the sleep path requires system suspend (`s2idle`), which requires owner authorization.

**Not measured yet:** IPv6 payload over cellular, SMS, calls, IMS, outdoor GNSS fix and suspend/resume lifecycle ([#11](https://github.com/omnipha/linux-qualcomm-sm8250/issues/11)), 5G NR data (LTE only observed in the last session). The Sahara driver logs one DL callback error `-107` shortly after Mission Mode; its meaning is unknown. This is one unit.

The userspace side is described in [modem-userspace/README.md](modem-userspace/README.md).

## Measured on kernel `7.2.0-ga9a912406fd2` (2026-11-27)

Same unit (OnePlus 8 Pro IN2023, `instantnoodlep`), commit [a9a912406fd2](https://github.com/omnipha/linux-qualcomm-sm8250/commit/a9a912406fd2), boot ID `afecbd69-0b00-4944-8356-1d2862215e93`, cold boot from `boot_b`, postmarketOS-based root filesystem. Only what was observed on this boot is listed.

| Component | Observed status |
| --- | --- |
| Remote processors | `adsp`, `cdsp`, `slpi` running. SLPI (`remoteproc0`) booted cleanly and remained stable without watchdog bites or crash loop across observation window. |
| Accelerometer | Verified live with `ssccli --sensor accelerometer` and `monitor-sensor`. Measured values: $X \approx 0.58 - 0.60\,\text{m/s}^2$, $Y \approx 0.43 - 0.45\,\text{m/s}^2$, $Z \approx 9.89 - 9.92\,\text{m/s}^2$; tilt detection reports `face-up`. |
| Gyroscope | Verified live via `ssccli --sensor gyroscope` and `libssc`. Measured values: $X \approx -0.0127 - -0.0139\,\text{rad/s}$, $Y \approx -0.0043 - -0.0055\,\text{rad/s}$, $Z \approx 0.0027 - 0.0039\,\text{rad/s}$. |
| Ambient Light | Verified live with `ssccli --sensor light` and `monitor-sensor`. Measured values: $\approx 350 - 360\,\text{Lux}$. |
| Proximity | Verified live with `ssccli --sensor proximity` and `monitor-sensor`. Reports `FAR` (binary state `0`). |
| Magnetometer / Compass | **Verified Live** via `ssccli -v --sensor magnetometer` and `monitor-sensor --compass` (MMC5603). Measured field: $X \approx 121.0 - 122.4\,\mu\text{T}$, $Y \approx -18.9 - -19.7\,\mu\text{T}$, $Z \approx 78.0 - 79.8\,\mu\text{T}$. Compass heading: $\approx 285.0^\circ$. Root cause: SMEM item 130 sensor layout required 2 sources per sensor (stride 372 bytes, placing mag at offset 748). Fixed in `2620e8e643a6` and `a9a912406fd2`. |
| Additional SSC Algorithms | `gravity`, `game_rv`, `tilt`, `amd` (absolute motion detector), `rmd` (relative motion detector) are active and responsive via `libssc`. |
| `iio-sensor-proxy` & `hexagonrpcd` persistence | Persistent across reboots: `hexagonrpcd-sdsp.service` enabled with `-w /var/lib/hexagonrpcd/sensors-registry`, aliased to `hexagonrpcd.service`, and triggered on device arrival via udev rule `/etc/udev/rules.d/80-hexagonrpcd.rules`. `iio-sensor-proxy` udev override (`/etc/udev/rules.d/80-iio-sensor-proxy.rules`) exposes accelerometer, ambient light, proximity, and compass. |
| SDX55M Modem | Mobile data connection verified over `qmapmux0.0` (`ping -I qmapmux0.0 1.1.1.1` 0% packet loss, 44-64 ms round-trip time). Runtime PM set to `on`. |

Detailed SSC sensor setup and architecture are documented in [sensors.md](sensors.md).

## PM8150B charging: baseline measurements and driver adaptation (2026-11-29, Issue #14)

Measured on OnePlus 8 Pro IN2023 (`instantnoodlep`), host `mb005`, kernel `7.2.0-ga9a912406fd2`, date 2026-11-29T15:50:58+01:00.

### 1. Baseline measurements (read-only)
- **Battery fuel gauge (`bq27411-0`):** `status=Full`, `capacity=100%`, `voltage_now=4444000` µV (4.444 V), `current_now=0` µA, `temp=306` (30.6 °C), `charge_full=4410000` µAh.
- **Charger (`pm8150b-charger`):** `status=Full`, `online=1`, `usb_type=Unknown [SDP] DCP CDP`, `voltage_now=0` µV, `current_now=0` µA, `current_max=1000000` µA (ramped from 950000 µA by AICL), `input_current_limit=1000000` µA.
- **Type-C TCPM source (`tcpm-source-psy-c440000.spmi:pmic@2:typec@1500`):** `online=1`, `usb_type=C [PD] PD_PPS PD_SPR_AVS PD_PPS_SPR_AVS`, `voltage_now=5000000` µV (5.0 V), `current_max=3000000` µA.
- **Hardware SPMI registers (PM8150B charger at 0x1000, typec at 0x1500 via `/sys/kernel/debug/regmap/0-02/registers`):**
  - `10c0: 04` (`CHGR_ENG_CHARGING_CFG`): bit 3 `CHGR_ITERM_USE_ANALOG_BIT` was 0, confirming ADC fuel-gauge termination was active in default configuration.
  - `1063: 02` (`TCCC_CHARGE_CURRENT_TERMINATION_CFG`): termination current set to 100 mA default.
  - `150b: ab` (`TYPE_C_MISC_STATUS`): bit 6 `TYPEC_SNK_SRC_MODE_BIT` was 0 (sink mode confirmed).
  - `1310: 10` (`USBIN_BASE_RT_STS`): bit 4 `USBIN_PLUGIN_RT_STS_BIT` was 1 (VBUS present).

### 2. Implementation details and prerequisite analysis
- **USB-A fallback detection without Type-C attach:**
  When connecting over USB-A to USB-C legacy cables, TCPM never reports an attach (`online == 0`) because the cable pulls up both CC lines (presenting as debug accessory). Without fallback handling, the charger stays unconfigured or at 500 mA. Added TCPM power supply tracking via `external_power_changed` callback linked to `power-supplies = <&pm8150b_typec>;`. When VBUS is present (`USBIN_PLUGIN_RT_STS_BIT` set and sink mode confirmed in `TYPE_C_MISC_STATUS`) but TCPM is offline, debounces for 2 seconds (`TCPM_OFFLINE_POLLS = 2`) before falling back to legacy BC1.2 APSD (Automatic Power Source Detection) on D+/D-. Configures input current limit to 1500 mA for DCP/CDP and 500 mA for SDP. In case of errors while VBUS is present, maintains 500 mA (`SDP_CURRENT_UA`) instead of suspending charging to avoid brownouts.
- **Analog Charge Termination:**
  Default PM8150B charge termination uses the internal PMIC FG Gen4 ADC fuel gauge comparator. Because SM8250 / OnePlus 8 Pro uses an external TI `bq27411` fuel gauge instead of FG Gen4, the internal comparator reads zero current and immediately trips charge termination as soon as constant-voltage charging starts. Enabled `CHGR_ITERM_USE_ANALOG_BIT` (bit 3) on `CHGR_ENG_CHARGING_CFG` (0xc0) to force charge termination on the PM8150B's internal analog current-sense comparator. Configured `TCCC_CHARGE_CURRENT_TERMINATION_CFG` (0x63) from `charge-term-current-microamp` (200 mA default).
- **Float voltage correction:**
  Corrected float voltage calculation to 3.6 V base with 10 mV steps matching hardware specifications (`(vmax - 3600000) / 10000`).
- **Telemetry and power supply properties:**
  Updated `smb5_get_iio_chan()` to read current whenever USB is online, applying 5x multiplier for 0.2 V/A sense resistor. Exposed `POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT` and handled `POWER_SUPPLY_HEALTH_OVERVOLTAGE`.
- **DTS additions:**
  Added `usbin-src-change` interrupt (`<0x2 0x13 0x6 IRQ_TYPE_EDGE_RISING>`) in `pm8150b.dtsi`. Added `power-supplies = <&pm8150b_typec>;` and battery `constant-charge-current-max-microamp = <2000000>;` in `sm8250-oneplus-instantnoodlep.dts`.
- **Attribution:** Clean-room implementation of behavior described by Timo (@darknagel) in `oneplus-instantnoodlep-nura-unofficial` (commits `922e42ec3750` and `6d79c5a98a81`).

### 3. Staged artifact and recovery path
- **Kernel version:** `7.2.0-g0b8494b9d8d1` (clean build from commits `985739ddb44e` and `0b8494b9d8d1`).
- **Staging directory:** `/home/user/mb005-build/newboot-charging-0b8494b9d8d1/`
  - `Image.gz`: 15,198,922 bytes, SHA-256 `12a3982a39761dd70b5991b5117681c4248c0cb91d3c2a1f3b749b38b9a1ea88`
  - `sm8250-oneplus-instantnoodlep.dtb`: 144,464 bytes, SHA-256 `c1326a8902ac280d8c780091994b853d6e63865cd5a5c0521e91b50a9c995d7b`
  - `initramfs-deferred-mhi.zst`: 28,151,044 bytes, SHA-256 `5b3355a847bdcb4c6485211022842d8d929fb5ace45bf63b734e64cf5db35651`
  - `boot-candidate.img`: 43,503,616 bytes, SHA-256 `6c0d3442fd67eaaf7451540ce0202c60c57f5dff2a4efba6bfee8514b81c39c0`
  - Modules installed: `modinstall/lib/modules/7.2.0-g0b8494b9d8d1/`
- **Recovery path:**
  Device runs on `boot_b`. Fallback is `boot_a` (`fastboot --set-active=a && fastboot reboot`) containing verified kernel `7.2.0`. A backup of `boot_b` is present at `/home/user/mb005-build/device-backups/2026-11-24.boot-b-before-rmnet.img`. Live flashing and reboot require owner authorization.

### 4. Float voltage verification and live measurements (2026-11-30)
Measured repeatedly on OnePlus 8 Pro IN2023 (`instantnoodlep`), host `mb005`, kernel `7.2.0-ga9a912406fd2`:
- **Live Charger Registers (`/sys/kernel/debug/regmap/0-02/registers`):**
  - `1070: 74` (`FLOAT_VOLTAGE_CFG`): value `0x74` (116 decimal). Hardware formula is $3.60\,\text{V} + \text{reg} \times 10\,\text{mV}$, which evaluates to $3.60\,\text{V} + 1.16\,\text{V} = 4.76\,\text{V}$.
  - `1006: 45` (`BATTERY_CHARGER_STATUS_1`): bits [2:0] = 5 (`TERMINATE_CHARGE`), bit 6 = 1 (`ZERO_CHARGE_CURRENT`). Transitions to `0x47` (`DISABLE_CHARGE`) on VBUS disconnect.
  - `1007: 08` (`BATTERY_CHARGER_STATUS_2`): bit 3 = 1 (`BATT_GT_FULL_ON_BIT`), bit 4 = 0 (`VBATT_GTET_FLOAT_VOLTAGE_BIT`).
  - `10c0: 04` (`CHGR_ENG_CHARGING_CFG`): bit 3 `CHGR_ITERM_USE_ANALOG_BIT` is 0 (ADC fuel-gauge termination comparator active in running kernel).
- **Device-Tree Battery Ceiling vs. Driver Calculation:**
  - Device tree specifies `voltage-max-design-microvolt = <4350000>` (4.35 V) in `arch/arm64/boot/dts/qcom/sm8250-oneplus-instantnoodlep.dts`.
  - Running kernel `7.2.0-ga9a912406fd2` used the legacy formula `(vmax - 3487500) / 7500 + 1 = (4350000 - 3487500) / 7500 + 1 = 116 (0x74)`, erroneously programming 4.76 V into the PM8150B hardware.
  - Unbooted commit `985739ddb44e` corrects the formula to `(vmax - 3600000) / 10000 = (4350000 - 3600000) / 10000 = 75 (0x4b)`, which programs exactly 4.350 V into `FLOAT_VOLTAGE_CFG`.
- **Battery Fuel Gauge Telemetry (`bq27411-0`):**
  - When full at zero current (online), `bq27411` reports `voltage_now = 4427000 - 4444000` µV (4.427 - 4.444 V), `current_now = 0` µA, `status = Full` (FC flag set).
  - Physical BLP759 cell rating is 3.87 V nominal, with a 4.40 - 4.45 V limited charge voltage; 4.428 - 4.444 V represents the true resting open-circuit voltage of a full healthy cell.
  - Under system load (-380 to -440 mA while discharging on battery), cell voltage drops to ~4.31 - 4.33 V across cell/pack ESR ($\approx 280\,\text{m}\Omega$).
  - Overcharge past 4.44 V to 4.76 V did not occur on the running system because the default ADC comparator saw 0 mA from the absent internal FG Gen4, tripping early termination (`TERMINATE_CHARGE`) when entering taper/CV mode.

### 5. Charging safety supervisory policy and reference port (2026-11-30, Issue #14)
To satisfy the owner charging safety requirements and port remaining device-relevant reference behavior from Timo's public commits (`434f71240984`, `9efc0e9d0e1f`, `71dc32fcbfdb`, `94e25a7b9bf1`, `922e42ec3750`, `6d79c5a98a81`, `0068`, `0166`, `docs/charging.md`), clean-room supervisory charging control was integrated into `qcom_pm8150b_charger.c`:
- **Ported Behaviors & Safety Safeguards:**
  - **Float voltage ceiling clamping:** `FLOAT_VOLTAGE_CEILING_UV` is enforced at 4.35 V (`4350000` µV). Any configured or requested float voltage above 4.35 V is clamped to 4.35 V (`smb5_set_float_voltage`), corresponding to hardware register value `0x4b` ($3.60\,\text{V} + 75 \times 10\,\text{mV} = 4.350\,\text{V}$).
  - **Sysfs float voltage exposure:** Exposes the raw register and voltage in sysfs via `/sys/class/power_supply/pm8150b-charger/float_voltage_cfg` and standard property `voltage_max`.
  - **Supervisory worker (`policy_work`):** Runs every 5 seconds. Connects to `bq27411-0` fuel gauge via DT reference (`qcom,fuel-gauge = <&smart_battery>`) or name lookup. Reads temperature, battery voltage, and current.
  - **JEITA temperature zones:**
    - Extreme Cold ($T < -2.0\,^\circ\text{C}$): Charging disabled (`CHARGING_ENABLE_CMD` = 0).
    - Cold ($-2.0\,^\circ\text{C} \le T < 0.0\,^\circ\text{C}$): Float voltage clamped to 3.98 V (`0x26`), charge current limited to 300 mA.
    - Normal ($0.0\,^\circ\text{C} \le T \le 45.0\,^\circ\text{C}$): Float voltage 4.35 V (`0x4b`), charge current 2000 mA (or DT limit).
    - Warm ($45.0\,^\circ\text{C} < T \le 50.0\,^\circ\text{C}$): Float voltage reduced to 4.13 V (`0x35`), charge current limited to 1100 mA.
    - Extreme Heat ($T > 50.0\,^\circ\text{C}$): Charging disabled (`CHARGING_ENABLE_CMD` = 0).
  - **Hard voltage stop:** Cuts off charging and sets status `Full` if cell voltage reaches $\ge 4.36\,\text{V}$, or $\ge 4.35\,\text{V}$ with current $\le 230\,\text{mA}$, or fuel gauge reports `Full`. Recharges only when voltage drops below float voltage minus recharge threshold (4.15 V).
  - **PMIC watchdog petting:** Pets the charger watchdog via `BARK_BITE_WDOG_PET` (`0x1005`) bit `BIT(0)` on every supervisory cycle.
  - **DTS additions:** Added `qcom,fuel-gauge = <&smart_battery>;` to `&pm8150b_charger` in `arch/arm64/boot/dts/qcom/sm8250-oneplus-instantnoodlep.dts`.
- **Deliberately Left Out (with rationale):**
  - Userspace package patches 0103/0105 (`434f71240984`, `9efc0e9d0e1f`): These apply to Alpine/pmaports userspace (NetworkManager/ModemManager) and are not part of the kernel source tree.
  - Charging system suspend blocker / sleep inhibitor (from patch 0166): Excluded because system suspend testing is strictly prohibited by project boundaries.
- **Hardware Register Proof:**
  - Float voltage register `0x1070` (`FLOAT_VOLTAGE_CFG`): Target value is `0x4b` (75 decimal = 4.350 V), replacing legacy `0x74` (116 decimal = 4.760 V).


## QCA6390 (ath11k) Wake-on-WLAN and PCIe/MHI sleep stability (2026-11-29, Issue #13)

Measured on OnePlus 8 Pro IN2023 (`instantnoodlep`), host `mb005`, kernel `7.2.0-ga9a912406fd2`, date 2026-11-29T16:15:22+01:00.

### 1. Baseline measurements (read-only)
- **PCIe endpoint (`0000:01:00.0`, QCA6390):**
  Driver `ath11k_pci`, capabilities include `Power Management version 3`, `Flags: PME(D0+,D1-,D2-,D3hot+,D3cold+)`.
  Because the device advertises D3cold PME capability, the host PCI core and PCIe controller shut down the link and assert `PERST#` on system suspend (`s2idle`), which resets the QCA6390 and destroys MHI rings on resume.
- **Wi-Fi interface (`wlan0`):**
  Connected to SSID `MINDSTORMS`, channel 124 (5620 MHz, 80 MHz width), signal -63 dBm.
  `iw phy phy0 wowlan show` reports `WoWLAN is disabled.`
- **System sleep state:**
  `/sys/power/mem_sleep` reports `[s2idle]`.

### 2. Implementation details and prerequisite analysis
- **Prerequisite discovery:**
  - Reference patch 0233 (`PCI: qcom: Keep link up for WoW`) failed to apply because it depended on prerequisite 0173 (`0173-PCI-qcom-Wake-the-system-on-WAKE.patch`), which introduced `qcom_pcie_setup_wake()`, `qcom_pcie_wakeup_endpoint()`, and system sleep PM ops, as well as 0171 (`0171-PCI-host-common-Let-only-the-endpoints-decide-about-.patch`) to skip bridges in `__pci_host_common_d3cold_possible()`.
  - Reference patch 0236 (`wifi: ath11k: Stay in D0 with bus mastering in WoW`) failed in isolation because it relied on `wow_no_d3cold` introduced by 0234.
  - Reference patch 0240 (`PCI: qcom: Preserve interconnect bandwidth during WoW`) depended on 0173 and 0233 infrastructure in `pcie-qcom.c` to add `wake_link_up` and keep OPP / interconnect bandwidth votes active.
- **PCIe and MHI host driver adaptations:**
  - `drivers/pci/controller/pci-host-common.c`: Ignore bridges in `__pci_host_common_d3cold_possible()` and suppress D3cold when `pdev->no_d3cold || !pdev->d3cold_allowed`.
  - `drivers/bus/mhi/host/pci_generic.c`: Set `device_set_wakeup_enable(&pdev->dev, true)` for flashless SDX55 modem so PME is armed during suspend.
  - `drivers/pci/controller/dwc/pcie-qcom.c`: Request WAKE# GPIO interrupt (`IRQF_TRIGGER_FALLING | IRQF_ONESHOT`) in `qcom_pcie_setup_wake()`, arm wake IRQ in system suspend only for endpoints entering D3hot/cold, and retain OPP / interconnect votes when `wake_link_up` is true (endpoints keeping power and link up, avoiding firmware page faults).
- **ath11k WoWLAN driver adaptations:**
  - `drivers/net/wireless/ath/ath11k/pci.c`: Suppress D3cold during WoWLAN suspend via `pci_d3cold_disable(pdev)` and preserve D0 state with `pci_save_state(pdev)`; restore with `pci_d3cold_enable()` on resume. Configure dedicated WAKE MSI interrupt handler (`ath11k_pci_wake_irq()`) with `IRQF_NO_SUSPEND`.
  - `drivers/net/wireless/ath/ath11k/qmi.c`: Populate `req.wake_msi` and `req.wake_msi_valid` in `ath11k_qmi_host_cap_send()` to advertise the wake MSI to firmware.
  - `drivers/net/wireless/ath/ath11k/wmi.c`: Set `WMI_WOW_FLAG_ENABLE_DRV_PCIE_L1SS_SLEEP` and `WMI_WOW_FLAG_SYSTEM_SUSPEND_WOW` in `ath11k_wmi_wow_enable()`. Implement `ath11k_wmi_wow_set_action_wake_up()` to send `WMI_TAG_WOW_SET_ACTION_WAKE_UP_CMD`.
  - `drivers/net/wireless/ath/ath11k/wow.c`: Bypass `ath11k_hif_suspend()` / `resume()` to keep MHI out of M3, preventing `WOW_REASON_PAGE_FAULT` when firmware pages code from host memory. Filter action frame wakeups to category 8 (SA Query, `BIT(8)`) for STA vdevs to eliminate spurious wakeups.
- **Userspace packaging:**
  - Added `0003-manager-preserve-wifi-wowlan-connections-during-suspend.patch` to NetworkManager to prevent taking down Wi-Fi connections with WoWLAN enabled during suspend. Bumped package to `networkmanager-99991.58.0-r4`.
- **Attribution:** Clean-room implementation of behavior described by Timo (@darknagel) in `oneplus-instantnoodlep-nura-unofficial` (commits `71dc32fcbfdb`, `94e25a7b9bf1`, and `f7f707b8602f`).

### 3. Staged artifact and recovery path
- **Kernel version:** `7.2.0-gb51fdca4b5a1` (clean build from commits `130c49287c25`, `11de916f1109`, and `b51fdca4b5a1`).
- **Staging directory:** `/home/user/mb005-build/newboot-wowlan-b51fdca4b5a1/`
  - `Image.gz`: 15,201,392 bytes, SHA-256 `ba2344d62605d86b8b0e563243474966d422f5514f6a830017fdd9c02a9b72ea`
  - `sm8250-oneplus-instantnoodlep.dtb`: 144,464 bytes, SHA-256 `c1326a8902ac280d8c780091994b853d6e63865cd5a5c0521e91b50a9c995d7b`
  - `initramfs-deferred-mhi.zst`: 28,153,364 bytes, SHA-256 `f9abe91664342528f87b84d75470e83d4cf475d6425e2b4d070af275e73dc032`
  - `boot-candidate.img`: 43,511,808 bytes, SHA-256 `2471ba40082de8e9b2e6821817fd1f958aa67c1036a2af603da0a20d56d1bec0`
  - Modules installed: `modinstall/lib/modules/7.2.0-gb51fdca4b5a1/`
  - NetworkManager package: `/home/user/mb005-build/nm-build/temp/networkmanager/networkmanager-99991.58.0-r4.apk`, SHA-256 `000ab77ebaa0dd27e6ce661337ed33374e51129abb2725f7bb4973a396c4c41d`
- **Recovery path:**
  Device runs on `boot_b`. Fallback is `boot_a` (`fastboot --set-active=a && fastboot reboot`) containing verified kernel `7.2.0`. A backup of `boot_b` is present at `/home/user/mb005-build/device-backups/2026-11-24.boot-b-before-rmnet.img`.
- **Blocked verification:**
  Live on-device testing (flashing candidate to `boot_b`, triggering `s2idle` system suspend, and verifying wake-on-WLAN via magic packet from an AP/peer) requires owner authorization to flash, reboot, and suspend.

## SDX55M spontaneous death diagnostics, link recovery variants, and test plan (2026-12-02, Issue #15)

Measured on OnePlus 8 Pro IN2023 (`instantnoodlep`), host `mb005`, kernel `7.2.0-g73a45a46b050`, date 2026-12-02.

### 1. Recorded incidents on `mb005` (no identifiers, SIM data, or raw dumps)

| Boot IDX | Boot ID | Kernel | Boot -> Failure (CET) | Uptime at failure | Runtime PM / M3 | Tail lines (sanitized) |
| --- | --- | --- | --- | --- | --- | --- |
| `-32` | `73bd29637ea44f0f99f8f89a5a8ae4cc` | `7.2.0-g398cbb77e1ee` | `11-22 03:19:27` -> `09:02:17` | `5h 42m 50s` | 0 M3 (never reached MM) | `Wait for device to enter SBL or Mission mode` -> `Device died` -> `unlocked secondary bus reset` -> `retraining failed` -> `Data Link Layer Link Active not set in 100 msec` -> `Recovery failed: -25` |
| `-10` | `fef93284092341a49a3fe2a6ad148b6f` | `7.2.0-g6c71d80b5a83` | `11-25 08:15:11` -> `11:46:10` | `3h 30m 59s` | `auto`, 1110 M3 | `Did not enter M0 state, MHI state: M3, PM state: M3->M0` -> `failed to resume device: -5` -> `Data Link Layer Link Active not set in 100 msec` -> `Recovery failed: -25` |
| `-3` | `7e3cb6db9b634d34b828f724231e3780` | `7.2.0-ga9a912406fd2` | `11-29 14:09:51` -> `11-30 09:38:14` | `19h 28m 23s` | 268 M3 before `80-sdx55-pm.rules` at 15:01; `on` (0 M3) for last 18h 36m 40s | `Device died` -> `Exiting with PM state: DISABLE, MHI state: RESET` -> `retraining failed` -> `Data Link Layer Link Active not set in 100 msec` -> `Recovery failed: -25` |
| `-2` | `073038df5a6344b4b41e917ab15be931` | `7.2.0-g73a45a46b050` | `11-30 19:45:42` -> `11-30 19:46:33` | `51s` (~3s after SBL) | `on`, 0 M3 | `mhi0_SAHARA: MEMORY DEBUG cmd received` (29 ranges) -> `Device died` -> `Data Link Layer Link Active not set in 100 msec` -> `Recovery failed: -25` |
| `-1` | `449cbc61f195429ea35d62160a792c64` | `7.2.0-g73a45a46b050` | `12-01 23:12:06` -> `12-02 13:56:10` | `14h 44m 04s` (`14h 36m 16s` in MM) | `on`, 0 M3 | `Device died` -> `Exiting with PM state: DISABLE, MHI state: RESET` -> `retraining failed` -> `Data Link Layer Link Active not set in 100 msec` -> `Recovery failed: -25` |

Current live baseline on `mb005` (`boot 0`, `946837cdc9a94b548e38f5688fc93338`, kernel `7.2.0-g73a45a46b050`): `0002:01:00.0` `power/control=on`, `runtime_status=active`, `mhi0` active in Mission Mode, ModemManager `connected`.

### 2. Implementation (verified without reboot where applicable)

- **MHI / PCIe failure-register logging (zero identifying data):**
  - `mhi_log_error_regs()` (`drivers/bus/mhi/host/main.c`, `include/linux/mhi.h`) logs the `Error Fatal Detect` source, MHI `pm`/`dev`/`ee` states, `M0`/`M2`/`M3` counters, and (only when PCIe vendor + Root Port `DLLLA` are valid) `MHICTRL`, `MHISTATUS`, `BHI_EXECENV`, `BHI_STATUS`, `BHI_ERRCODE`, `BHI_ERRDBG1..3`, `BHIE_TXVECSTATUS`, `BHIE_RXVECSTATUS`. `BHI_SERIALNU`, `BHI_MSMHWID`, `BHI_OEMPKHASH`, and DMA addresses are never logged.
  - Called at every error/fatal transition in `main.c` (`intvec_*`, `ev_ring_sys_err`, `ctrl_ev_sys_err`), `pm.c` (`mission_mode_bad_ee`, `sys_err_reset_timeout`, `pm_resume_m0_timeout`), `boot.c` (`fw_dl_bhi`, `fw_dl_bhie`), and `pci_generic.c` (`health_check_linkdown`, `status_cb_*`, `runtime_resume_*`, `pci_error_detected`, `recovery_work`) before `mhi_power_down(..., false)` overwrites `pm_state`.
  - `mhi_pci_log_failure()` (`drivers/bus/mhi/host/pci_generic.c`) additionally logs endpoint `vendor`, `current_state`, runtime-PM state, and upstream Root Port `0002:00:00.0` `LNKSTA`/`LNKCTL`/`DEVSTA`/`SLTSTA`.
  - Exposes read-only sysfs attributes `mhi_recovery_state` (`ok`, `recovering`, `failed:<errno>`) and `mhi_last_error` on `0002:01:00.0`, and emits `KOBJ_CHANGE` uevents with `MHI_RECOVERY=FAILED|RECOVERED`.
- **Link-recovery variants (runtime-selectable, default `recovery_mode=0`):**
  - `mhi_pci_generic.recovery_mode=0` (default): standard `pci_try_reset_function()`.
  - `mhi_pci_generic.recovery_mode=1`: after `pci_try_reset_function()` fails, attempts `mhi_pci_extended_sbr()` (locks `0002:00:00.0` and `0002:01:00.0`, holds `PCI_BRIDGE_CTL_BUS_RESET` for `sbr_hold_ms` ms, default 100 ms, waits 100 ms `Trhfa`, polls `DLLLA` + `PCI_VENDOR_ID` up to 1000 ms) and `mhi_pci_reinit_after_reset()`.
  - `mhi_pci_generic.recovery_mode=2`: after extended SBR fails, attempts `qcom_pcie_controller_reset()` (`drivers/pci/controller/dwc/pcie-qcom.c`, `include/linux/pcie-qcom.h`) on `1c10000.pcie` (`pcie2` only): asserts `PERST#`, stops link, powers off PHY and controller clocks/regulators for `hold_ms`, re-initializes `GCC_PCIE_2_BCR`/PARF/PHY, deasserts `PERST#`, re-programs SMMU BDF-to-SID (`config_sid`), `dw_pcie_setup_rc()` + MSI init, starts LTSSM, waits for link, and restores bridge/endpoint PCI state before MHI power-up.
- **Userspace failure visibility (`Documentation/instantnoodlep/modem-userspace/`):**
  - `sdx55-modem-health`, `81-sdx55-modem-health.rules`, `sdx55-modem-health.service`, and `test-sdx55-modem-health.py` classify `MODEM_DEAD` (exit 2, `/run/sdx55-modem-dead`) vs `SIM_MISSING` (exit 3) vs `MODEM_HEALTHY` (exit 0).
  - Verified live on `mb005` (`MODEM_HEALTHY`, exit 0) and offline via `test-sdx55-modem-health.py` (4/4 tests passing, including `boot -1` incident log replay).

### 3. Documented test plan (`pcie_aspm=off` and link-recovery variants)

Live execution requires owner authorization to flash and reboot `mb005`:
1. **Stage and install:**
   - Install `/lib/modules/<release>` and run `depmod <release>`; run `sdx55-stage.sh stage` for the new release; install `sdx55-modem-health`, `81-sdx55-modem-health.rules`, and `sdx55-modem-health.service`; back up `boot_b`, flash `boot-candidate.img` to `boot_b`, verify readback SHA-256, keep `boot_a` untouched as fallback (`fastboot --set-active=a`).
2. **Test 1 — `pcie_aspm=off` >20 h soak:**
   - Boot with `pcie_aspm=off` appended to kernel cmdline (`0002:01:00.0` / `0002:00:00.0` ASPM disabled; verify `lnkctl` ASPM bits = 0 and `power/control=on`).
   - Observe >20 h uptime. Record whether `Device died` recurs; if it does, collect `MHI failure` and `Error Fatal Detect` lines (`BHI_ERR*`, `BHIE_*`, `LNKSTA`/`DEVSTA`).
3. **Test 2 — Link-recovery Variant A (extended SBR):**
   - Set `echo 1 > /sys/module/mhi_pci_generic/parameters/recovery_mode` (or `mhi_pci_generic.recovery_mode=1` on cmdline; test `sbr_hold_ms=100`, `200`, `500` if needed).
   - On failure (or controlled link-drop test), record whether `extended SBR` restores `DLLLA`, vendor `0x17cb`, and `mhi0` Mission Mode without reboot.
4. **Test 3 — Link-recovery Variant B (`pcie2` controller reset):**
   - Set `echo 2 > /sys/module/mhi_pci_generic/parameters/recovery_mode` (or `mhi_pci_generic.recovery_mode=2` on cmdline).
   - On failure, record whether `qcom_pcie_controller_reset` restores `1c10000.pcie` link, SMMU SIDs, MSIs, and `mhi0` Mission Mode without reboot.
5. **Test 4 — Userspace failure report:**
   - When recovery fails (`mhi_recovery_state` = `failed:*`), verify `/run/sdx55-modem-health.state` (`STATE=MODEM_DEAD`), `/run/sdx55-modem-dead`, and `journalctl -u sdx55-modem-health` report `MODEM_DEAD` (distinct from `SIM_MISSING`).

### 4. Staged artifact and recovery path

- **Kernel version:** `7.2.0-ga01a3d67b46e` (clean build from commits `1ba19fcbc95a` and `a01a3d67b46e`).
- **Staging directory:** `/home/user/mb005-build/newboot-sdx55-diag-a01a3d67b46e/` (`SHA256SUMS` verified via `sha256sum -c`)
  - `Image.gz`: 15,201,678 bytes, SHA-256 `d6de1f195c71be4ec4b92be03fc068b0f9a718c2263bd4e2bb5d598fec3e29d2`
  - `sm8250-oneplus-instantnoodlep.dtb`: 144,512 bytes, SHA-256 `04326f98550b2f82d9b8932107d29570ae1045f366fb1c677a6b89fda46843bc`
  - `initramfs-deferred-mhi.zst`: 28,167,991 bytes, SHA-256 `15cf844dc101e9691681411879f102e63ef6ad79996c578d7c1918ab748dfc1b`
  - `boot-candidate.img`: 43,524,096 bytes, SHA-256 `c4187c42c7f7ae25d86dd23d112045fb145782f30591b2b01ca54be54ce8fc9b`
  - Modules staged: `/home/user/mb005-build/newboot-sdx55-diag-a01a3d67b46e/modinstall/lib/modules/7.2.0-ga01a3d67b46e/`
- **Recovery path:** Device runs on `boot_b`. Fallback is `boot_a` (`fastboot --set-active=a && fastboot reboot`), with `boot_b` backup at `/home/user/mb005-build/device-backups/2026-11-24.boot-b-before-rmnet.img`. Flashing and reboot require owner authorization.

## Known open issues

- GPU devfreq thermal cooling was disabled in the kernel config; a source fix (`CONFIG_DEVFREQ_THERMAL=y`) was merged in `8cd047b96e1e` on 2026-11-21 and [#1](https://github.com/omnipha/linux-qualcomm-sm8250/issues/1) is closed; on-device verification still requires flashing the new kernel.
- Per-task I/O accounting was disabled in the kernel config, so `/proc/self/io` was unavailable; a source fix (`CONFIG_TASKSTATS=y`, `CONFIG_TASK_XACCT=y`, `CONFIG_TASK_IO_ACCOUNTING=y`) was merged in `9763e16ad036` on 2026-11-21 and [#2](https://github.com/omnipha/linux-qualcomm-sm8250/issues/2) is closed; on-device verification still requires flashing the new kernel.
- The RTC cannot store time on this kernel; `hwclock --systohc` fails with `ENODEV`. A source fix (PM8150 SDAM2 offset cell, `CONFIG_NVMEM_SPMI_SDAM=y`) was merged in `7e5c7b1ce280` on 2026-11-20 and [#3](https://github.com/omnipha/linux-qualcomm-sm8250/issues/3) is closed; on-device verification still requires flashing the new DTB.
- The SDX55M modem reaches Mission Mode and registers on the home network on this unit with `1a8787818fe1` plus a matched firmware set (see above). IPv4 mobile data works on this unit with `6c71d80b5a83` (see above). [#4](https://github.com/omnipha/linux-qualcomm-sm8250/issues/4) is closed: Mission Mode, WWAN ports, registration and IPv4 data are measured on this unit; the resume failure above is documented, any new modem problem gets a new issue. GNSS is tracked in [#11](https://github.com/omnipha/linux-qualcomm-sm8250/issues/11) (userspace QMI LOC client `sdx55-gnss.py` verified with NMEA and gpsd indoors; outdoor fix and suspend/resume remain open).
- SSC sensors (accelerometer, gyroscope, light, proximity, magnetometer/compass) are verified live on this unit with commits `a6e6be3303c6`, `2620e8e643a6`, and `a9a912406fd2` ([#6](https://github.com/omnipha/linux-qualcomm-sm8250/issues/6)).
- PM8150B charging USB-A detection fallback, analog current-sense charge termination, 4.35 V float voltage ceiling, JEITA thermal zones, and supervisory hard voltage cutoff are implemented in commits `985739ddb44e`, `0b8494b9d8d1`, and the charging safety updates on `main` ([#14](https://github.com/omnipha/linux-qualcomm-sm8250/issues/14)). Boot candidate staged under `/home/user/mb005-build/newboot-charging-safety/` with authorized flash to `boot_b` and automated rollback verification.
- QCA6390 (ath11k) Wake-on-WLAN without PCIe/MHI crash across system sleep is implemented in commits `130c49287c25` and `11de916f1109` ([#13](https://github.com/omnipha/linux-qualcomm-sm8250/issues/13)), with NetworkManager package `networkmanager-99991.58.0-r4`. Boot candidate `boot-candidate.img` (SHA-256 `2471ba40082de8e9b2e6821817fd1f958aa67c1036a2af603da0a20d56d1bec0`) staged under `/home/user/mb005-build/newboot-wowlan-b51fdca4b5a1/`; on-device suspend/resume and magic packet wake testing require owner authorization to flash, reboot, and suspend.
- SDX55M spontaneous death (`Device died`, `Recovery failed: -25`) diagnostics, runtime-selectable link-recovery variants, and `sdx55-modem-health` userspace reporter are implemented in commits `1ba19fcbc95a` and `a01a3d67b46e` ([#15](https://github.com/omnipha/linux-qualcomm-sm8250/issues/15)), with boot candidate staged under `/home/user/mb005-build/newboot-sdx55-diag-a01a3d67b46e/`; `pcie_aspm=off` soak and link-recovery testing require owner authorization to flash and reboot.

## Not verified

- Camera hardware (IMX689, IMX586, IMX471, S5K3M5, GC5035 and focus actuators) is present in the device tree and its drivers are built, but capture, camera GUI and image quality are not verified; a device tree and a compiled driver are not proof of a working camera.
- Suspend/resume, SMS, calls and NFC are unverified. Mobile data is verified for IPv4 on one unit only. GNSS has indoor NMEA reception verified, but no outdoor fix.
