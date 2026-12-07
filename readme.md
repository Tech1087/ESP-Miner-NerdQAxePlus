[![](https://dcbadge.vercel.app/api/server/3E8ca2dkcC)](https://discord.gg/3E8ca2dkcC)

# NerdQX custom firmware (ESP-Miner-NerdQAxePlus fork)

| Supported target | ESP32-S3 · NerdQX (`BOARD=NERDQX`, 4× BM1370) |
| ----------------- | --------------------- |
| Based on | [shufps/ESP-Miner-NerdQAxePlus](https://github.com/shufps/ESP-Miner-NerdQAxePlus) `v1.1.3` |
| Toolchain | ESP-IDF v5.3.x (built and run with v5.3.4) |

A fork of the official NerdQAxe firmware, tuned for the NerdQX. The firmware version follows
the official release it is based on (currently **v1.1.3**). **Everything that differs from the
official source is listed in [CHANGELOG.md](CHANGELOG.md).** In short:

- **New web console** (single file, no npm) and a **six-page LCD console**: per-chip data, share
  path timing, chain check, merged-mining detection, solo odds, found-block log.
- **Auto-tuner:** clock, per-chip trim and core voltage within limits you set (temperature,
  power, fan noise), with the last proven point kept across restarts.
- **Bitcoin Core (solo)** pool mode: mine from your own node with `getblocktemplate`
  ([docs/BITCOIN_CORE.md](docs/BITCOIN_CORE.md)).
- **Latency and Wi-Fi tuning** (HT20, 1 kHz tick, lwIP in IRAM, faster TCP retransmit), faster
  logging, core dumps readable over the API.
- **Removed:** AxeOS, InfluxDB, Discord alerts, OTP.

Other `BOARD` targets come from the official tree but are not tested in this fork. For them, and
for the official releases and web flasher, use the
[official repository](https://github.com/shufps/ESP-Miner-NerdQAxePlus) (or its successor
[nerd-os-rs](https://github.com/shufps/nerd-os-rs)).

Credits to the devs:
- Official NerdQAxe firmware: @shufps and contributors
- BitAxe devs on OSMU: @skot/ESP-Miner, @ben and @jhonny
- NerdAxe dev @BitMaker
- Bitcoin Core mode ported from nerd-os-rs

License: GPL-3.0 (see [LICENSE](LICENSE)).

## Build and flash

```bash
git clone --recursive https://github.com/Tech1087/ESP-Miner-NerdQAxePlus
cd ESP-Miner-NerdQAxePlus
# with ESP-IDF v5.3.x set up (. $IDF_PATH/export.sh)
export BOARD=NERDQX
idf.py set-target esp32s3
idf.py build
```

This gives `build/esp-miner.bin` (firmware) and `build/www.bin` (web interface).

- **Update a running miner:** upload the firmware first, wait for the restart, then `www.bin`.
  Settings are kept. On the official firmware (AxeOS → Settings → Update) the firmware file must
  be named exactly `esp-miner-NerdQX.bin` and the web interface `www.bin`, so the releases use
  those names. A build makes `build/esp-miner.bin`; rename it before updating from the official
  firmware. This firmware's own System page accepts either name.
- **Over USB** (first install or recovery): `idf.py -p /dev/ttyACM0 flash monitor`. Writes the
  firmware, the web interface and the bootloader; saved settings are kept.

If you downloaded the source as a ZIP instead of cloning, `components/libsecp256k1/libsecp256k1`
is empty (GitHub ZIPs leave out submodules): run `git submodule update --init --recursive` in a
clone, or clone with `--recursive` as above.

## Other ways to build (from the official readme)

### Using Docker

Docker containers allow to use the toolchain without installing `esp-idf` on the system.

#### 0. TL;DR - `esp-miner.bin`, `www.bin`
```bash

# only once
cd docker
./build_docker.sh
cd ..

# only needed if you cloned without --recursive
git submodule update --init --recursive

export BOARD="NERDQX"
./docker/idf.sh set-target esp32s3

# after each change on the source code
./docker/idf.sh build
```

Afterwards you will have a `esp-miner.bin` and `www.bin` in your `build` directory.


#### 1. First build the docker container

```bash
cd docker
./build_docker.sh
```

#### 2. How to use it

There are several scripts in the `docker` directory but what is most flexible is to just start the container as bash via

```bash
./docker/idf-shell.sh
```

You will get a new terminal that provides tools like:
- `idf.py`
- `bitaxetool`
- `esptool.py`
- `nvs_partition_gen.py`

The current repository will be mounted to `/home/builder/project`.

The default `builder` user has `uid:gid = 1000:1000` (like the main user on *buntu/Mint)

#### 3. Compiling & Flashing using the shell

#### 3.1. Just flashing with dockered `bitaxetool` with factory binary

(no `idf-shell.sh` version)

```bash
./docker/bitaxetool.sh --config config.cvs --firmware esp-miner-factory-NerdQX.bin -p /dev/ttyACM0
```

##### 3.2. Compiling & Flashing using BitAxe tool

(inside of `idf-shell.sh`)

```bash
# start idf-shell
./docker/idf-shell.sh

# set board
export BOARD="NERDQX"

# set target and build the binaries
idf.py set-target esp32s3
idf.py build

# merge all partitions including config into a single binary
./merge_bin.sh esp-miner-factory-NerdQX.bin

bitaxetool --config config.cvs --firmware esp-miner-factory-NerdQX.bin -p /dev/ttyACM0
```

#### 3.3. All manual steps for building and flashing

(inside of `idf-shell.sh`)

```bash
# start idf-shell
./docker/idf-shell.sh

# set board
export BOARD="NERDQX"

# set target and build the binaries
idf.py set-target esp32s3

# optional if you want to change the sdkconfig
idf.py menuconfig

# build the binaries
idf.py build

# creat config.bin nvm partition from config.cvs
nvs_partition_gen.py generate config.cvs config.bin 12288

# merge all partitions including config into a single binary
./merge_bin_with_config.sh esp-miner-factory-NerdQX.bin

# flash using esptool
esptool.py --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  --before=default_reset --after=hard_reset write_flash \
  --flash_mode dio --flash_freq 80m --flash_size 16MB 0x0 esp-miner-factory-NerdQX.bin
```


When done just `exit` the shell.


### Without Docker

Install bitaxetool from pip. pip is included with Python 3.4 but if you need to install it check <https://pip.pypa.io/en/stable/installation/>

```
pip install --upgrade bitaxetool
```

## Web interface

The web UI is a single static page in `main/http_server/www/` (`index.html` plus bundled fonts). There is no npm or Node.js step: `idf.py build` gzips the folder with `main/http_server/gzip_www.py` and packs it into `build/www.bin`.

To change the UI, edit `index.html` and rebuild. Opened from anywhere other than a miner (for example straight from disk), the page runs on built-in demo data, so layout changes can be checked in a browser before flashing.

Update order over the network: flash `build/esp-miner.bin` first, then `build/www.bin`, both from **System → Update**.

## Auto-tuner (NerdQX)

Settings → Auto-tuner tunes clocks and core voltage on the running miner. The four BM1370s share one core-voltage rail, so voltage is board-wide; clocks are per chip (a shared base clock plus a trim of −50 to +25 MHz per chip, in 6.25 MHz steps).

- **Max hashrate** climbs the base clock until the fan cap, chip limit, power cap or regulator current stops it, adding voltage only when chips need it. A single weak chip is trimmed down instead of raising the rail for all four; at the top of the range, chips with margin may run ahead of the base.
- **Efficiency** runs the base clock at the top of the range (lower if a limit says so) and walks the voltage down to the lowest value that keeps every chip stable. One weak chip may give up to 12.5 MHz instead of holding the whole rail higher.

It makes one change at a time: 60 s to settle, then 2 minutes of measurement. Each chip is judged by its hardware-error share (ASIC register 0x4C) and by its valid hashrate against what its own clock should give. Voltage goes up before any clock, and comes down only after the clocks. A point that holds for three windows is saved to NVS, and a reboot resumes from it. If the board loses more than 15% of its hashrate, the tuner goes back to the last proven point and pauses for 30 minutes. A second loss within 2 hours turns the tuner off and restores the manual settings. The fan PID and the overheat shutdown keep working unchanged.

Status and the last 24 decisions: Settings → Auto-tuner, or `GET /api/v2/tuner`.

## Building after 1.1.1's certificate change

1.1.1 pins a CA bundle (`certificates/`, see its README) because ESP-IDF's built-in list trusts roots involved in the eMudhra key compromise. CMake now refuses to configure with an old `sdkconfig`. Once, back it up and let it regenerate:

```bash
mv sdkconfig sdkconfig.old
export BOARD=NERDQX
idf.py set-target esp32s3
idf.py build
```

`python3 tools/test_ca_bundle.py` checks the bundle offline; `python tools/test_ca_bundle.py --build-dir build` (with the ESP-IDF environment sourced) checks the copy embedded in `esp-miner.bin`.

## Support

If this firmware is useful to you, Bitcoin donations are welcome. They go to the maintainer of
this fork, not to the authors of the official firmware; to support them, see the
[official repository](https://github.com/shufps/ESP-Miner-NerdQAxePlus).

**BTC:** `bc1q8t24zyc6rxspszjxnkkez80r5w4mztxhx49m9tvdglzfhejg69rsn4c4qe`

<img src="docs/images/donate-btc.svg" alt="QR code of the donation address" width="180">

Check that the address in your wallet matches the one above before sending.
