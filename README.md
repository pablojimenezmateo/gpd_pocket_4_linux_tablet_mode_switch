# GPD Pocket 4 Linux Tablet Mode Switch

Kernel module prototype for exposing `SW_TABLET_MODE` on the GPD Pocket 4 using
the built-in accelerometer.

This project was created because the Pocket 4 does not currently expose a
useful Linux-visible posture switch on this machine, while the internal
accelerometer does change reliably with chassis posture. The module polls the
internal `mxc4005` IIO accelerometer, classifies posture conservatively, and
publishes a virtual input switch device with `EV_SW` / `SW_TABLET_MODE`.

## Status

- Working on a real GPD Pocket 4
- Exposes `SW_TABLET_MODE`
- Intended as a practical prototype, not an upstream-ready driver
- Current classifier is strongest for notebook vs tablet-flat transitions
- Tent / rotated-back thresholds may still need calibration on other units

## Requirements

- Hardware:
  - GPD Pocket 4
- Kernel:
  - Linux with IIO enabled
  - `mxc4005` accelerometer driver available and working
  - input subsystem enabled
  - loadable module support enabled
- Runtime:
  - root access
  - `systemd` if you want automatic boot-time loading
- Build dependencies:
  - `make`
  - `gcc`
  - kernel headers matching the running kernel

On Ubuntu / Debian, the usual build prerequisites are:

```bash
sudo apt install build-essential linux-headers-$(uname -r)
```

## Repository Layout

```text
Makefile
gpd_pocket4_tablet_mode.c
gpd-pocket4-tablet-mode-kmod.service
README.md
```

## How It Works

The module:

- finds the `mxc4005` IIO device by name through `iio_bus_type`
- binds directly to the accelerometer X/Y/Z channels
- polls the sensor periodically
- classifies posture with hysteresis
- exposes a virtual input device with `SW_TABLET_MODE`

Current classification policy:

- `SW_TABLET_MODE=0`:
  - gravity dominantly on `-Y`
  - treated as notebook/clamshell posture
- `SW_TABLET_MODE=1`:
  - gravity dominantly on `-Z`
  - or dominantly on `+Y`
  - or dominantly on `+Z`
  - treated as tablet / tent / rotated-back posture
- ambiguous transition positions:
  - keep the previous state

This is intentionally conservative. If the chassis is not clearly in notebook
mode, the module prefers tablet mode so the internal keyboard can be disabled
reliably by the desktop stack.

## Build

```bash
make
```

This should produce:

```text
gpd_pocket4_tablet_mode.ko
```

## Install

Install the module and the systemd service template with:

```bash
sudo make install
```

This will:

- build `gpd_pocket4_tablet_mode.ko`
- install the module to `/lib/modules/$(uname -r)/extra/`
- run `depmod -a`
- install `gpd-pocket4-tablet-mode-kmod.service` to `/etc/systemd/system/`
- run `systemctl daemon-reload`

After installation, enable the service:

```bash
sudo systemctl enable --now gpd-pocket4-tablet-mode-kmod.service
```

## Uninstall

Remove the installed files with:

```bash
sudo make uninstall
```

`make uninstall` will try to disable and stop the service first, then remove:

- `/lib/modules/$(uname -r)/extra/gpd_pocket4_tablet_mode.ko`
- `/etc/systemd/system/gpd-pocket4-tablet-mode-kmod.service`

## Manual Test

Before loading the module, make sure you are not also running a userspace
tablet-mode daemon that exposes another `SW_TABLET_MODE` device.

Load the module:

```bash
sudo insmod ./gpd_pocket4_tablet_mode.ko
```

Check that the module loaded:

```bash
dmesg | tail
```

You should see log lines similar to:

```text
gpd_pocket4_tablet_mode: loaded using IIO sensor 'mxc4005'
gpd_pocket4_tablet_mode: state=notebook x=... y=... z=...
```

Check that the input device exists:

```bash
grep -A8 -B1 "GPD Pocket 4 Tablet Mode Switch (kernel)" /proc/bus/input/devices
```

Check the current switch value:

```bash
EVENT=$(python3 - <<'PY'
from pathlib import Path
for e in sorted(Path("/sys/class/input").glob("event*")):
    dev = e / "device"
    if (dev / "name").exists() and (dev / "name").read_text().strip() == "GPD Pocket 4 Tablet Mode Switch (kernel)":
        print(e.name)
        break
PY
)

sudo evtest --query /dev/input/$EVENT EV_SW SW_TABLET_MODE
echo $?
```

Expected result:

- exit code `0`: notebook mode
- exit code `10`: tablet mode

Unload the module:

```bash
sudo rmmod gpd_pocket4_tablet_mode
```

## Install at Boot with systemd

The repository includes a service template at:

```text
gpd-pocket4-tablet-mode-kmod.service
```

It uses `modprobe gpd_pocket4_tablet_mode`, so it loads the installed module
from the normal kernel module search path after `make install`.

If you prefer to install manually, copy the module to your target module
directory, run `depmod -a`, install the service file to `/etc/systemd/system/`,
then enable it:

```bash
sudo install -m 0644 gpd_pocket4_tablet_mode.ko /lib/modules/$(uname -r)/extra/gpd_pocket4_tablet_mode.ko
sudo depmod -a
sudo install -m 0644 gpd-pocket4-tablet-mode-kmod.service /etc/systemd/system/gpd-pocket4-tablet-mode-kmod.service
sudo systemctl daemon-reload
sudo systemctl enable --now gpd-pocket4-tablet-mode-kmod.service
```

Check service status:

```bash
systemctl status gpd-pocket4-tablet-mode-kmod.service
```

## Module Parameters

You can override module parameters at load time:

```bash
sudo insmod ./gpd_pocket4_tablet_mode.ko threshold=800 margin=150 poll_interval_ms=200 stable_samples=3
```

Available parameters:

- `sensor_name`
  - default: `mxc4005`
- `threshold`
  - default: `800`
- `margin`
  - default: `150`
- `poll_interval_ms`
  - default: `200`
- `stable_samples`
  - default: `3`

## Known Limitations

- This is an out-of-tree module.
- It is tuned for the sensor orientation observed on one Pocket 4.
- It assumes the internal accelerometer is available as `mxc4005`.
- It does not currently infer fine-grained posture labels such as
  `notebook`, `tent`, `tablet`, and `rotated` separately; it only exports
  the Linux-standard binary switch `SW_TABLET_MODE`.
- It does not use a firmware posture signal because none was found to be
  reliably consumable from Linux on this machine.

## Troubleshooting

If the module fails to load:

- confirm kernel headers match `uname -r`
- confirm Secure Boot is not blocking unsigned modules
- confirm the running kernel supports module loading

If the module loads but does not switch:

- confirm the accelerometer works:

```bash
cat /sys/bus/iio/devices/iio:device*/name
cat /sys/bus/iio/devices/iio:device0/in_accel_x_raw
cat /sys/bus/iio/devices/iio:device0/in_accel_y_raw
cat /sys/bus/iio/devices/iio:device0/in_accel_z_raw
```

- confirm the input device exists:

```bash
grep -A8 -B1 "GPD Pocket 4 Tablet Mode Switch (kernel)" /proc/bus/input/devices
```

- inspect kernel logs:

```bash
dmesg | tail -n 100
```
