# NerdQX custom firmware — changes from the official source

**Version:** v1.1.3 (the version string follows the official release it is based on)
**Based on:** [shufps/ESP-Miner-NerdQAxePlus](https://github.com/shufps/ESP-Miner-NerdQAxePlus), tag `v1.1.3` (commit `b687ea6`), GPL-3.0
**Target board:** NerdQX (`BOARD=NERDQX`, ESP32-S3, 4× BM1370)
**Toolchain used:** ESP-IDF v5.3.4

This file lists every difference from the official v1.1.3 source: what was added, what was
removed, what was fixed, and which official features this tree does not carry.

## Status and testing

- Runs daily on a NerdQX on a Stratum V1 pool.
- The **Bitcoin Core (solo)** mode was tested end to end against Bitcoin Core 32.1 on regtest
  (see below). It has not mined a mainnet block and has not been run on the board against a
  mainnet node.
- Other `BOARD` targets are inherited from the official tree. They are not tested here and some
  official board features are missing (see *Official features not in this tree*).

---

## Added

### Web interface (replaces AxeOS)
- A new single-file web console (`main/http_server/www/index.html`), dark theme, English only,
  works at phone width. The Angular AxeOS app is gone.
- Built into `www.bin` at compile time by `main/http_server/gzip_www.py` (gzip + SPIFFS image).
  No Node.js or npm needed: `idf.py build` produces `esp-miner.bin` and `www.bin`.
- Views: **Dashboard**, **Settings**, **System**, **Swarm**, and **CAN** (shown only when a CAN
  extension is fitted).
- Dashboard panels: hashrate (1 min / 10 min / 1 h / 1 day windows), per-ASIC table, auto-tuner,
  pool, share path timing, solo odds, recent blocks, mempool, found blocks, share
  distribution, power and cooling, fans.
- Pool panel: status, host, worker, pool difficulty, ICMP ping and packet loss, stratum response
  time (last / average), accepted / rejected, coinbase outputs, chain check, merged-mining
  detection. In dual-pool mode both pools are shown, each with its own best share.
- Settings only ask for a restart when a change needs one (e.g. a pool protocol change). Other
  pool edits apply live.
- System: device and network info, firmware and web UI upload with progress, core dump
  summary / download / erase, live log, statistics reset.
- Opening the file directly in a browser shows demo data, for layout work without a miner.

### LCD console (replaces the stock screens)
- Six pages in the same style as the web console (Chakra Petch fonts), cycled with button 1:
  1. **Dashboard:** hashrate, % of expected, efficiency, chip temperature and power rings, shares, best.
  2. **ASICs:** per-chip hashrate against the expected rate, temperature, clock and trim, errors,
     hashrate vs the other chips, share count vs an even split (σ).
  3. **Tuner:** state and countdown, running and proven point, what limits it, last window, range,
     recent events.
  4. **Pool:** status, host, worker, difficulty, ping, stratum response, best shares. Dual-pool
     mode shows both pools side by side. A Bitcoin Core pool shows node, height, transactions,
     fees, template age and blocks.
  5. **Power:** input power / voltage / current, core voltage, fans, VR temperature scaled to its
     shutdown point with the tuner cap marked, chip temperatures with the tuner limit marked.
  6. **Bitcoin:** tip height, difficulty, network hashrate, halving, fees, solo odds, price.
- First-start Wi-Fi portal page with a QR code to join the setup access point.

### Auto-tuner (`main/tuner/`)
- Tunes core voltage (board-wide; the four chips share one rail) and clock (shared base clock plus
  a per-chip trim in 6.25 MHz steps).
- Modes: **max hashrate** or **efficiency**. Settings: clock range, voltage range, chip
  temperature limit, power cap, fan-duty cap (noise limit).
- One change per evaluation, then a settle time and a measuring window. Each chip is judged on
  its hardware-error share (ASIC register 0x4C) and its valid hashrate against what its clock
  should give.
- Safe ordering: voltage goes up before a clock goes up, and comes down only after clocks came down.
- Remembers the last proven point in NVS and returns to it after a restart. Steps down at once on
  over-temperature, power or regulator-current limits.
- The board's hard limits are enforced in the UI, the API and the saved settings.
- Decision logic (`tuner_core`) has no ESP-IDF dependencies, so it can be simulated on a PC.
- API: `GET /api/v2/tuner` (state, per-chip stability, proven point, recent events),
  `POST /api/v2/tuner/reset` (forget the proven point).

### Per-chip control and health
- Per-chip clock (addressed PLL writes) and per-chip version-rolling frequency.
- **Dynamic version rolling** (`vrFrequencyAuto`): each chip's version-rolling rate follows its
  clock and stays below the rate at which it would repeat versions inside one job.
- Per-chip health, re-evaluated continuously: 10-minute mean hashrate against the other chips
  (warn at −3 %, critical at −5 %) and a share-count z-score against an even split.

### Share path timing (`main/share_metrics.*`)
- **New job → ASICs:** pool `mining.notify` received → first job sent to the chips.
- **Nonce → submit:** ASIC result → `mining.submit` written to the socket.
- **Submit → accept:** `mining.submit` → the pool's answer. Stratum V1 pairs the answer with its
  submit by JSON-RPC id; Stratum V2 pairs acknowledgements in submit order.
- Each value is shown as last / average. `/api/system/info` also reports `responseTime`
  (AxeOS-compatible).

### Pool and chain checks
- **Chain check:** each job's coinbase height and difficulty bits are compared with Bitcoin's
  tip, so a pool sending work for another chain (BCH, BSV, testnet) is flagged.
- **Merged-mining detection:** the coinbase is decoded for AuxPoW commitments (scriptSig or
  OP_RETURN, with slot count), Rootstock, Core DAO and other OP_RETURN data. Payout outputs are
  listed, and changes are logged.
- **Found-block log:** blocks found are stored in NVS with time, difficulty and pool, and shown
  in the UI. `POST /api/system/reset-found-blocks` clears it.

### Bitcoin Core solo mining (getblocktemplate)
- A third pool protocol, **Bitcoin Core (solo)** (`protocol: 2`), ported from nerd-os-rs
  2.0.0-test.1. The miner builds blocks from your own node: no pool in between, and the whole
  reward goes to your address.
- Waits for new blocks with `waitfornewblock` (Core 29+), falling back to polling
  `getbestblockhash` every 2 s. On a new block it switches the chips to an empty block at once,
  then streams the full template into PSRAM (one template per block).
- The coinbase is tagged `/<board model>/` (e.g. `/NerdQX/`) and has the witness commitment.
  Payouts can go to bech32, bech32m (Taproot) or legacy P2PKH/P2SH addresses.
- A share meeting the network target becomes a full block, streamed to the node with `submitblock`.
- Needs only five RPC calls (`getblocktemplate, submitblock, waitfornewblock, getbestblockhash,
  getmininginfo`), so the miner's login can be limited with `rpcwhitelist`.
- Shown in the web UI and on the LCD: height, transactions, fees, block reward, template age and
  read time, node answer age, long-poll vs polling, blocks submitted / accepted, last error.
- Setup guide: [docs/BITCOIN_CORE.md](docs/BITCOIN_CORE.md). API fields: `pools[].gbt` in
  [docs/API.md](docs/API.md).
- **Optional node-side bridge** `tools/gbt-proxy/`: keeps Bitcoin Core on its cookie login, with
  RPC on localhost only. It passes only the five calls, only from the miner's IP, and runs as a
  hardened systemd service (one install script, with uninstall).
- **Tests** `test/gbt/`: 150 unit checks (hashing, addresses, merkle, coinbase, template
  parser, vectors from nerd-os-rs), plus an end-to-end run against a regtest bitcoind that
  CPU-mines real blocks through the firmware's own job and header code.

### Network data
- `GET /api/v2/network`: price, tip height, network hashrate / difficulty and fees from the
  mempool endpoint (also used by the LCD).
- The mempool fetcher keeps one connection per cycle (one TLS handshake), allows 10 s timeouts,
  rejects bad answers instead of overwriting good values, and refreshes tip and fees every cycle
  but price and hashrate every 10 minutes.

### Diagnostics
- **Core dumps** are always captured to the `coredump` partition on a crash:
  `GET /api/system/coredump/summary`, `GET /api/system/coredump` (decode with
  `idf.py coredump-info`), `DELETE /api/system/coredump`.
- **Faster logging** (`main/console_log.*`): each log line goes to the UART driver in one write
  instead of one byte at a time.
- Wi-Fi health report every 5 minutes with channel, bandwidth and PHY mode. Counters are reset
  per report, so each block is a 5-minute delta.

### Latency and Wi-Fi tuning
- Wi-Fi station runs **HT20** (more robust on a busy 2.4 GHz band; stratum needs < 1 kB/s).
- FreeRTOS tick **1000 Hz** (was 100 Hz).
- lwIP hot path in IRAM, `tcpip` task on core 0 with the Wi-Fi task.
- TCP timer interval 100 ms (was 250 ms): a lost stratum packet is resent after about 200–400 ms
  instead of 0.5–1 s.
- Stratum lines are logged after they are sent, so a log line never delays a share.

### Build options
- `sdkconfig.defaults.debug`: `-Og` and full heap poisoning, for debugging.
- `sdkconfig.defaults.psram80`: PSRAM at 80 MHz (default 40 MHz). Validate on a unit with USB
  access first.
- Use with `idf.py -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.debug" build`.

---

## Fixed

### In this tree
- **Wi-Fi crash loop at boot** with ESP-IDF 5.3.4
  ([esp-idf #17674](https://github.com/espressif/esp-idf/issues/17674)): `pmksa_cache_flush`
  could read a NULL cache when Wi-Fi settings were applied before Wi-Fi started. Guarded through a
  linker wrap (`main/network/wifi_pmksa_guard.c`).
- **Optimisation level:** the official `sdkconfig.defaults` set both the debug (`-Og`) and the
  performance option in the same Kconfig choice, so builds came out `-Og`. Now performance only.
- Heap poisoning `COMPREHENSIVE` → `LIGHT` in normal builds (overrun canaries stay, without filling
  every allocation).
- Stratum response time pairs each `mining.submit` with its own answer by JSON-RPC id, instead of
  the next answer that arrives.
- `SYSTEM_task` stack 4096 → 6144 bytes (it now fills the LCD snapshot).
- The ping success callback runs on a 6144-byte stack (the 2048-byte default overflowed when logging).
- lwIP statistics are no longer left cumulative (16-bit counters wrapped silently).
- Settings read back the saved manual clock and voltage while the tuner runs, not the tuner's
  running values.
- A Bitcoin Core pool whose protocol was changed in the settings waits for the restart instead of
  running the old task type.

### From the official v1.1.3 release (all included)
- `setVrFrequency` ignores 0; the settings handlers check `vrFrequency > 0`.
- OTA restarts the device when an update fails.
- Ping task lock-order fix (a deadlock risk when pools are saved without a restart).
- Stratum API input validation; extranonce2 bounds and out-of-memory checks in job creation.
- Coinbase varint decoding fix.
- Wi-Fi reconnects after a scan timeout.
- DNS / W5500 network fixes; Stratum V2 extranonce check.
- WebSocket file descriptor handled atomically.
- Pool host read through a copying getter (no shared buffer across tasks).

---

## Removed

| Removed | Notes |
| --- | --- |
| AxeOS (Angular web UI) and its translations | Replaced by the new web console (English only). No npm in the build. |
| InfluxDB export | `components/influx`, influx task, API and settings. The `monitoring/` Grafana stack went with it. |
| Discord alerts | Watchdog, block-found and coinbase alerts, API and settings. |
| OTP / TOTP two-factor protection | `main/otp`, `/api/v2/otp*`, `python-otp-gen`, the OTP test. The API has no login (see Security). |
| Stock LCD screens | Replaced by the six-page console. |
| NerdAxe Gaia board | Board, theme and the TPS546 per-board VIN / IOUT limits it needed. |
| `sdkconfig.coredump` overlay | Core dumps are always on (see Diagnostics). |
| `feature-freeze.yml` workflow | The official repo's notice that closes pull requests. |
| `/api/v2/identify` fields `otp`, `coreDumpDownload` | No longer apply. |

## Official features not in this tree

These are in the official v1.1.3 but not in this firmware, because this tree branched from an
earlier version and these were not carried over:

- **W5500 Ethernet HAT auto-detection** on the NerdQAxe family (the NerdQX can't use the HAT
  anyway: its temperature mux shares the HAT's clock pin). On-board W5500 support (Q1370/Q1373)
  is still here.
- **Update from GitHub releases** inside the web UI (here: upload `esp-miner.bin` and `www.bin`).
- **Clearing all-time statistics** (`?allTime=1`); here a statistics reset clears session values.
- The `X-ESP-App-ELF-SHA256` response header.
- Docker build image `espressif/idf:v5.3.6` (this tree's Dockerfile still uses v5.3.3; builds were
  done with v5.3.4).

## Security notes

- With OTP removed, anyone on your LAN can change settings, flash firmware and download the core
  dump (which can contain Wi-Fi credentials). Keep the miner on a trusted network.
- In Bitcoin Core mode the RPC login is sent as HTTP Basic auth over the LAN. Give the miner its
  own `rpcauth` user limited with `rpcwhitelist`, or use `tools/gbt-proxy`.

## API summary (additions)

| Method | Path | |
| --- | --- | --- |
| GET | `/api/v2/tuner` | auto-tuner status |
| POST | `/api/v2/tuner/reset` | forget the proven point |
| GET | `/api/v2/network` | price, tip, network hashrate / difficulty, fees |
| GET / DELETE | `/api/system/coredump`, GET `/api/system/coredump/summary` | core dump |
| POST | `/api/system/reset-found-blocks` | clear the found-block log |
| GET | `/api/v2/dashboard` | adds `asics[].health`, `sharePath`, `history`, `chain`, `coinbase`, `foundBlockLog`, `power` details, `pools[].gbt` |
| GET/PATCH | `/api/v2/settings` | adds `tuner`, `boardLimits`, `vrFrequencyAuto`, `pools[].protocol: 2` |

Full field list: [docs/API.md](docs/API.md).

## Credits

- Official firmware: [shufps/ESP-Miner-NerdQAxePlus](https://github.com/shufps/ESP-Miner-NerdQAxePlus)
  and its contributors, itself based on the NerdAxe / Bitaxe ESP-Miner.
- Bitcoin Core mode: ported from [shufps/nerd-os-rs](https://github.com/shufps/nerd-os-rs) 2.0.0-test.1.
- NerdQX hardware: IxTech.
- License: GPL-3.0, same as the official source (see `LICENSE`).
