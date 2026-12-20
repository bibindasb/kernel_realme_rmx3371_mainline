# SDX55M userspace (OnePlus 8 Pro)

State: **registration and IPv4 mobile data work on one unit**. With a firmware set matched to the booted slot the modem goes online and registers (LTE/5G NR); with the generic installed set it stayed offline (QMI error 52, `DeviceNotReady`). Data needs `CONFIG_RMNET=m` (kernel `6c71d80b5a83` or later). See
[../STATUS.md](../STATUS.md) for the measured state. Measured on one unit only,
kernel `7.2.0-g6c71d80b5a83`, postmarketOS (Alpine, systemd), 2026-11-25.

The kernel provides MHI, Sahara, QRTR and WWAN. The modem additionally needs
userspace helpers that serve its file system requests and provision the SIM.
Those helpers are not part of this repository: they come from the
[Nura reference port](https://github.com/darknagel/oneplus-instantnoodlep-nura-unofficial),
`modem/` directory, **pinned to commit `c15014dc571947d0bfec251fcba59bf006f880b4`** (the `modem/` directory is byte-identical at the later local commit `2b25a23`, which is not published).
The reference repository carries no license file, so its scripts are not copied
here. Follow its [modem README](https://github.com/darknagel/oneplus-instantnoodlep-nura-unofficial/blob/c15014dc571947d0bfec251fcba59bf006f880b4/modem/README.md)
and `modem/install.sh` at that commit.

What was installed on the test unit from that revision:

| Part | Installed as | Purpose |
| --- | --- | --- |
| `rfsd.py` | `/usr/local/bin/sdx55-rfsd`, `sdx55-rfsd.service` | answers the modem's remote file system requests over QRTR |
| `efssave.py` | `/usr/local/bin/sdx55-efssave`, udev rule `79-sdx55-efssave.rules` | stores the EFS on devcoredump events |
| `sdx55-sim.py` | `/usr/local/bin/sdx55-sim`, `sdx55-sim.service` | loads `mhi_net`, starts ModemManager, provisions a present USIM |
| `modemstate.py` | `/usr/local/bin/sdx55-modemstate` | sets the modem online/offline over QMI DMS |
| `sdx55-gnss.py` | `/usr/local/bin/sdx55-gnss` | clean-room QMI LOC client over QRTR (fallback for gpsd to `/dev/gnss-sdx55`) |
| `80-sdx55-pm.rules` | `/etc/udev/rules.d/80-sdx55-pm.rules` | event-driven udev rule holding PCIe `power/control=on` after Mission Mode |
| `sdx55-modem-health` | `/usr/local/bin/sdx55-modem-health`, `81-sdx55-modem-health.rules`, `sdx55-modem-health.service` | classifies `MODEM_DEAD` vs `SIM_MISSING` on MHI/PCI failure without identifying data |
| rules and conf | `78-mm-sdx55-qrtr.rules`, `sdx55-mhi-net.conf`, ModemManager drop-in | port tagging, module load, MM settings |

## Event-Driven Runtime-PM Rule (`80-sdx55-pm.rules`)

The SDX55M modem PCIe endpoint (`0002:01:00.0`) previously experienced runtime-PM resume failures after entering M3. An initial boot oneshot (`mb005-modem-pmtest.service`) wrote `on` to `power/control` at 14:10:10, but subsequent checks showed `power/control` had returned to `auto` and the link entered M3.

**Root cause:** When `mhi0` transitions to Mission Mode (at 14:10:13), the MHI host driver (`drivers/bus/mhi/host/pci_generic.c`, `mhi_pci_status_cb`) handles `MHI_CB_EE_MISSION_MODE` by calling `pm_runtime_allow(&pdev->dev)`. This overrides any earlier write to `power/control`, enabling runtime suspend.

**Solution:** The boot oneshot is disabled and replaced by `/etc/udev/rules.d/80-sdx55-pm.rules`:
```udev
ACTION=="change", SUBSYSTEM=="mhi", KERNEL=="mhi[0-9]*", ENV{EXEC_ENV}=="MISSION MODE", ATTR{../power/control}="on"
ACTION=="add", SUBSYSTEM=="mhi", KERNEL=="mhi*_IP_HW0", ATTR{../../power/control}="on"
ACTION=="add|bind", SUBSYSTEM=="net", KERNEL=="mhi_hwip*", ATTR{../../../power/control}="on"
```
This event-driven rule enforces `power/control=on` immediately when Mission Mode is signalled and when data interfaces appear, without fixed sleeps.

## Patched ModemManager

Stock Alpine ModemManager does not handle the SDX55 on MHI/QRTR (`Failed to find
net port`). [modemmanager/](modemmanager/) holds the APKBUILD and the patches
used for the test build (`1.25.95_git20261005-r8`, upstream commit `7f0bf17ab518`).
Patches 0003 to 0006 add the `mhi_net` data port, multiplexing by default, the
bearer handling and the WDS event change.
Patch 0007 (`0007-broadband-modem-qmi-reset-only-net-subsystem-ports.patch`) fixes
modem recreation without a SIM by resetting only net subsystem ports in `reset_ports()`.

Build on the device:

```sh
apk add alpine-sdk
abuild-keygen -a -n
cd Documentation/instantnoodlep/modem-userspace/modemmanager
abuild -F -d -r    # needs the -dev makedepends from the APKBUILD
apk add --allow-untrusted ~/packages/*/aarch64/{libmm-glib,modemmanager,modemmanager-systemd,modemmanager-udev}-1.25.95_git20261005-r8.apk
```

On the test unit `elogind-dev` had to be dropped from `makedepends` because it
conflicts with the systemd on the device, and `systemd-dev` was installed
instead of `eudev`. The result is a locally signed package, installed with
`--allow-untrusted`.

## Patched NetworkManager (Sleep Preservation)

[networkmanager/](networkmanager/) contains the APKBUILD and clean-room patches
`0002-manager-preserve-modem-connections-during-suspend.patch` and
`0003-manager-preserve-wifi-wowlan-connections-during-suspend.patch` for `networkmanager-99991.58.0-r4`.
During system sleep, NetworkManager by default tears down active connections.
Patch 0002 leaves modem devices (`NM_DEVICE_TYPE_MODEM`) connected across system suspend,
preserving the active cellular bearer and IP configuration so incoming traffic can wake
the system.
Patch 0003 extends sleep preservation to Wi-Fi devices configured for Wake-on-WLAN
(`device_is_wake_on_lan`), preventing the post-resume teardown and re-association so the
connection that woke the device is maintained without changing MAC addresses.

Built package (`networkmanager-99991.58.0-r4.apk`) SHA-256: `000ab77ebaa0dd27e6ce661337ed33374e51129abb2725f7bb4973a396c4c41d`.
Evaluating this change live requires system suspend (`s2idle`), which requires owner authorization.

## SDX55 GNSS (QMI LOC via QRTR)

GNSS is available through two complementary paths: the native ModemManager integration (standard path for GeoClue and desktop applications) and a clean-room standalone client `sdx55-gnss.py` (fallback path for `gpsd`).

### 1. ModemManager Standard Path (Primary)

ModemManager 1.25.95 natively drives the SDX55 Location engine over QRTR via its `qcom-soc` plugin (`qrtr3`):
- **Capabilities:** `3gpp-lac-ci, gps-raw, gps-nmea, agps-msa, agps-msb`, SUPL server (`supl.google.com:7275`), and Qualcomm XTRA assistance support.
- **Enabling GPS:**
  ```sh
  mmcli -m 0 --location-enable-gps-nmea --location-enable-gps-raw
  mmcli -m 0 --location-set-gps-refresh-rate=1
  ```
- **NMEA Stream:** Standard NMEA 0183 sentences ($GPGSA, $GNGNS, $GPRMC, $GNGSA, $GPGSV, $GLGSV, $GPVTG, $GPGGA) are received from the modem and published on D-Bus (`org.freedesktop.ModemManager1.Modem.Location`, property `Location`, queryable via `mmcli -m 0 --location-get`).
- **Disabling & Restoring:**
  ```sh
  mmcli -m 0 --location-disable-gps-nmea --location-disable-gps-raw
  mmcli -m 0 --location-enable-3gpp --location-disable-agps-msb --location-set-disable-signal
  ```
- **GeoClue Integration:** GeoClue 2 natively consumes location updates directly from ModemManager over D-Bus (`[modem-gps]` source in `/etc/geoclue/geoclue.conf`), requiring no intermediate character device.
- **Why gpsd Cannot Consume from ModemManager Directly:** The SDX55 on MHI/QRTR has no physical or virtual serial/TTY device nodes (`/dev/tty*`), so ModemManager does not expose a `/dev/` character device. Because `gpsd` does not have a D-Bus client backend and reads only from serial ports, PTYs, or sockets, `gpsd` cannot consume from ModemManager directly.

### 2. Standalone QMI LOC Client (Fallback for gpsd)

When applications require `gpsd` or a standard POSIX pseudo-terminal interface, the clean-room Python client `sdx55-gnss.py` connects directly to the SDX55 Location service (QMI LOC, service ID 16) over QRTR (`AF_QIPCRTR`):
- **Transport & Discovery:** Uses QRTR lookup (`QRTR_TYPE_NEW_LOOKUP = 10` on `QRTR_PORT_CTRL = 0xfffffffe`) to dynamically discover the LOC service (found at node 3, port 93, instance 2).
- **Service Configuration:**
  - Client revision: negotiated to 2 (`QMI_LOC_SERVICE_CLIENT_REVISION`, 0x0020).
  - Engine lock: set to unlocked / none (`QMI_LOC_SET_ENGINE_LOCK`, 0x003a).
  - NMEA sentences: enabled standard sentence types (`QMI_LOC_SET_NMEA_TYPES`, 0x003e, mask `0x39f` for GGA, RMC, GSV, GSA, VTG, GLGSV, GNGSA, GNGNS).
  - Time injection: current UTC wall-clock time injected on start (`QMI_LOC_INJECT_UTC_TIME`, 0x0038).
  - Positioning mode: standalone GNSS (`QMI_LOC_SET_OPERATION_MODE`, 0x004a, mode 4).
  - Event registration: registered for NMEA indications (`QMI_LOC_REGISTER_EVENTS`, 0x0021, flag `0x04`).
- **Session Lifecycle:** Continuous tracking started with 1 Hz fix interval (`QMI_LOC_START`, 0x0022). On SIGINT or SIGTERM, the client cleanly stops tracking (`QMI_LOC_STOP`, 0x0023), removes the pseudo-terminal symlink, and exits.
- **Pseudo-Terminal (PTY) Bridge:** Creates a pseudo-terminal pair in raw mode (permissions 0666) with a symlink at `/dev/gnss-sdx55` for `gpsd` (the symlink exists only while the fallback client runs).
- **Self-Test Option:** `python3 sdx55-gnss.py --test [seconds]` runs a standalone verification test checking discovery, session start, NMEA stream capture, fix inspection, and session stop.
- **Integration with gpsd:** Verified with `gpsd 3.27.3-r1` (`gpsd -N -D 2 -S 2947 /dev/gnss-sdx55`; `gpsd` is inactive by default). `gpsd` auto-detects driver `NMEA0183` and serves sentences via `gpspipe -r` (raw NMEA) and `gpspipe -w` (JSON TPV/SKY reports).
- **Usage Rule:** Do not run `sdx55-gnss.py` while ModemManager holds an active GPS session to prevent conflicting requests over QRTR. The systemd units `sdx55-gnss.service` and `sdx55-gnss-sleep.service` are kept disabled by default for fallback use.

## Failure Visibility (`sdx55-modem-health`)

When the SDX55M modem dies (`Device died` / `Recovery failed: -25`), the kernel destroys MHI channel devices (`mhi0_IP_HW0`, `mhi0_IPCR`) and ModemManager drops the modem object (`mmcli -L` prints `No modems were found`), which can be mistaken for a missing SIM or absent hardware.

`sdx55-modem-health` inspects `/sys/bus/pci/devices/0002:01:00.0` (including `mhi_recovery_state` and `mhi_last_error`), `/sys/bus/mhi/devices/mhi0*`, current-boot kernel markers (`journalctl -k -b 0`), and `mmcli -L -J` / `mmcli -m <path> -J` (stripped of IMEI/IMSI/ICCID/operator fields) to classify the modem unambiguously:

- `MODEM_DEAD` (exit 2): `mhi_recovery_state` is `failed:*` or MHI channels vanished after `Device died` / `Recovery failed` / `Did not enter M0` and ModemManager sees no modem (`NOT a missing SIM`). Writes `/run/sdx55-modem-dead` and `/run/sdx55-modem-health.{state,json}`.
- `SIM_MISSING` (exit 3): Modem PCIe/MHI is alive in Mission Mode and ModemManager reports `state=failed` with `state-failed-reason` in `sim-missing`, `sim-error`, or `esim-no-profiles`.
- `MODEM_FAILED` (exit 4): Modem alive in Mission Mode, ModemManager `state=failed` for another reason.
- `MODEM_INIT` (exit 1): Modem still booting / waiting for Mission Mode or ModemManager.
- `MODEM_HEALTHY` (exit 0): Modem alive in Mission Mode and registered/connected; removes any stale `/run/sdx55-modem-dead` marker.

Install on the root filesystem (as root):
```sh
install -m 0755 Documentation/instantnoodlep/modem-userspace/sdx55-modem-health /usr/local/bin/sdx55-modem-health
install -m 0644 Documentation/instantnoodlep/modem-userspace/81-sdx55-modem-health.rules /etc/udev/rules.d/81-sdx55-modem-health.rules
install -m 0644 Documentation/instantnoodlep/modem-userspace/sdx55-modem-health.service /etc/systemd/system/sdx55-modem-health.service
systemctl daemon-reload
udevadm control --reload
```

Verify offline classification logic (no reboot or live fault required):
```sh
python3 Documentation/instantnoodlep/modem-userspace/test-sdx55-modem-health.py -v
```

## Known state and limits

- Run `sdx55-stage.sh stage` (see `../sdx55-stage.sh`) before the boot, so the 17 loader images come from the modem partition of the booted slot. Without it the modem stayed offline.
- ModemManager still lists slot 2 as primary slot; the UIM primary session is slot 1 and registration works.
- The staging path is release specific (`/lib/firmware/updates/<kernel release>/qcom/sdx55m`). Re-run `sdx55-stage.sh stage` for every new kernel release and reboot once afterwards.
- `rmnet` must be loaded at boot: put `rmnet` into `/etc/modules-load.d/rmnet.conf`.
- Mobile data, reproduced steps on the test unit: `nmcli connection add type gsm ifname '*' con-name mobile-o2 gsm.apn internet connection.autoconnect yes connection.autoconnect-retries 0 ipv4.route-metric 900 ipv6.route-metric 900`. No `nmcli connection up` and no wait loop: NetworkManager activates the profile itself when ModemManager reports the modem. Measured 2026-11-29 on kernel `7.2.0-ga9a912406fd2`: boot 14:09:51, modem reported 14:10:53, `mobile-o2` auto-activated 14:11:02, IP 14:11:06, about 60 s after boot. ModemManager creates `qmapmux0.0` (multiplexed). WLAN keeps the default route (metric 600), cellular is the second default route (metric 900). Verified with `ping -I qmapmux0.0 1.1.1.1` and `curl --interface qmapmux0.0 https://example.com` (HTTP 200).
- Do not use `mmcli --simple-connect ... multiplex=none`: the bearer lands on `mhi_hwip0` and drops all packets (100 percent loss).
- GNSS: QMI LOC service discovery, session start/stop, NMEA streaming via `/dev/gnss-sdx55`, and gpsd integration verified on one unit indoors ("No fix, indoor"). Outdoor fix and suspend/resume lifecycle remain open (#11).
- Wi-Fi to cellular failover: routing switches in both directions by metric (Wi-Fi off: default route moves to `qmapmux0.0` at once; Wi-Fi on: back to `wlan0` in about 10 s, measured 2026-11-29). Already open TCP connections stay bound to the lost Wi-Fi address until their timeout (about 60 s, `ETIMEDOUT`, measured with a long-polling client). Android closes these sockets when a network is lost; here `CONFIG_INET_DIAG_DESTROY` is not set. Not addressed yet.
- IPv6 payload over cellular, SMS, calls, and IMS are untested. Data across reboots is verified (2026-11-29).
- Keep EFS, modem firmware, calibration data and SIM identifiers out of logs and
  issues.
