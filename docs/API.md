# NerdQAxe REST API

All endpoints require access from the local network (RFC 1918 private IPs, localhost, `.local` hostnames).

Responses are `application/json` unless noted otherwise.

---

## V2 Endpoints

### Identify

#### `GET /api/v2/identify`

Lightweight endpoint for device identification (no polling).

```json
{
  "deviceModel": "NerdQAxe+",
  "defaultTheme": "default",
  "can": {
    "enabled": false
  }
}
```

---

### System

#### `GET /api/v2/system`

Device info, network status and memory. Used by the System page (polled every 5s).

```json
{
  "deviceModel": "NerdQAxe+",
  "asicModel": "BM1370",
  "version": "1.2.3",
  "uptimeSeconds": 86400,
  "lastResetReason": "RESET_POWERON",
  "network": {
    "hostname": "nerdqaxe",
    "ssid": "MyWiFi",
    "macAddr": "AA:BB:CC:DD:EE:FF",
    "ipAddr": "192.168.1.42",
    "wifiStatus": "SYSTEM.WIFI_CONNECTED",
    "wifiRSSI": -55
  },
  "memory": {
    "freeHeap": 4000000,
    "freeHeapInt": 120000
  }
}
```

---

### Dashboard

#### `GET /api/v2/dashboard`

Real-time mining telemetry. Used by the Home page (polled every 2s).

**Query parameters** (all optional):

| Param | Type | Description |
|---|---|---|
| `ts` | uint64 | History start timestamp (ms since epoch). Presence enables `history` in response. |
| `cur` | uint64 | Client's current timestamp for clock-drift compensation. |
| `limit` | uint32 | Max history data points (capped at 1000). |
| `historySpan` | uint64 | History window in ms (default 1h, max 3h). |

```json
{
  "system": {
    "uptime": 86400,
    "shutdown": false,
    "boardError": 0,
    "overheatTemp": 75,
    "vrOverheatTemp": 75
  },
  "performance": {
    "hashRateTimestamp": 1716700000000,
    "hashRate": 1200.5,
    "hashRate1m": 1195.0,
    "hashRate10m": 1198.3,
    "hashRate1h": 1200.0,
    "hashRate1d": 1199.7,
    "windows": [
      { "span": 60,    "hashRate": 1195.0, "coveredSec": 60,  "full": true },
      { "span": 600,   "hashRate": 1198.3, "coveredSec": 540, "full": false },
      { "span": 3600,  "hashRate": 1198.3, "coveredSec": 540, "full": false },
      { "span": 86400, "hashRate": 1198.3, "coveredSec": 540, "full": false }
    ],
    "bestDiff": 1234567.89,
    "bestSessionDiff": 234567.89,
    "sharesAccepted": 4200,
    "sharesRejected": 3,
    "frequency": 525,
    "asicCount": 4,
    "smallCoreCount": 672
  },
  "power": {
    "watts": 15.2,
    "min": 0,
    "max": 25,
    "voltage": 5.1,
    "voltageMin": 4.8,
    "voltageMax": 5.5,
    "currentA": 2.98,
    "currentAMin": 0,
    "currentAMax": 5.0,
    "coreVoltageActual": 1.15
  },
  "thermal": {
    "asicTemp": 58.5,
    "vrTemp": 45.2,
    "vrTempInt": 52.0,
    "asicTemps": [57.5, 58.0, 59.0, 58.5],
    "fans": [
      { "speed": 72, "rpm": 3200 },
      { "speed": 65, "rpm": 2800 }
    ]
  },
  "stratum": {
    "poolMode": 0,
    "activePoolMode": 0,
    "usingFallback": false,
    "totalBestDiff": 1234567.89,
    "poolBalance": 0,
    "pools": [
      {
        "active": true,
        "host": "solo.ckpool.org",
        "port": 3333,
        "user": "bc1q...",
        "connected": true,
        "activeProtocol": 0,
        "encrypted": false,
        "accepted": 4200,
        "rejected": 3,
        "bestDiff": 1234567.89,
        "pingRtt": 42,
        "pingLoss": 0,
        "stratumRttMs": { "last": 61.2, "avg": 58.7, "count": 4203 },
        "poolDifficulty": 10000,
        "networkDifficulty": 88000000000000
      },
      {
        "active": false,
        "host": "fallback.pool.org",
        "port": 3333,
        "user": "bc1q...",
        "connected": false,
        "activeProtocol": 0,
        "encrypted": false,
        "pingRtt": 0,
        "pingLoss": 0
      }
    ]
  },
  "can": {
    "hasExtension": false,
    "enabled": false
  },
  "coinbase": {
    "blockHeaders": [
      {
        "pool": 0,
        "blockHeight": 850000,
        "networkDifficulty": 88000000000000,
        "scriptSig": "...",
        "coinbaseValueTotalSatoshis": 312500000,
        "coinbaseValueUserSatoshis": 303125000,
        "verificationOk": true,
        "verificationFailCount": 0,
        "verificationCheckCount": 42
      }
    ],
    "pools": [
      { "mode": 1, "maxFee": 3.0, "force": false },
      { "mode": 0, "maxFee": 5.0, "force": false }
    ]
  },
  "history": { }
}
```

Per-ASIC and share-path fields (added with the NerdQX Console UI):

```json
"performance": { "...": "...", "foundBlocks": 0, "totalFoundBlocks": 0 },
"asics": [
  {
    "temp": 64.13, "hashRate": 2001.4, "shares": 1394, "bestDiff": 2190000,
    "hashRate10m": 2003.5, "windowSamples": 120, "vsPeersPct": 0.0, "vsExpectedPct": -0.31,
    "sharesZ": 0.11, "health": 0, "healthReason": ""
  }
],
"sharePath": {
  "jobLatencyMs":     { "last": 6.1,  "avg": 6.4,  "count": 131 },
  "nonceToSubmitMs":  { "last": 2.9,  "avg": 3.1,  "count": 498 },
  "submitToAcceptMs": { "last": 17.8, "avg": 18.6, "count": 498 },
  "lastAcceptAgeSec": 7,
  "lastRejectAgeSec": -1
}
```

- Health (firmware-side, every 5 s): `hashRate10m` is the mean of the last `windowSamples` 5-second readings (up to 120 = 10 min). `vsPeersPct` compares it with the mean of the other chips (single-chip boards: with frequency × small cores, also given as `vsExpectedPct`). `sharesZ` = (shares − N/n) / √(N·(1/n)·(1−1/n)), 0 until each chip expects 50 shares. `health`: 0 ok, 1 drift (`vsPeersPct` ≤ −3 with ≥ 60 samples, or `sharesZ` ≤ −3.5), 2 check (≤ −5 / ≤ −5). `healthReason` is `"hashrate"`, `"shares"` or empty. Level changes are logged by `hashrate_monitor`.
- `asics[].hashRate` is GH/s from the chip's nonce counter; `shares` counts nonces at or above the ASIC difficulty since boot; `bestDiff` is the chip's best nonce this session.
- `jobLatencyMs`: pool line carrying `mining.notify` received → first job from it sent to the ASICs. `nonceToSubmitMs`: ASIC result dequeued → `mining.submit` written. `submitToAcceptMs`: submit written → pool result received (all pools together; per pool it is `stratum.pools[].stratumRttMs`). `last` plus an EWMA (α = 1/8); a metric object is empty until its first sample. Ages are `-1` until the first event.

`pools[].bestDiff`: best nonce difficulty found on that pool's jobs this session. Resets at boot, when that pool's settings change, or on Reset. In dual pool mode each pool keeps its own; the top-level `bestSessionDiff` is the higher of the two.

`system.vrOverheatTemp`: the VR shutdown temperature (°C, Fan 2's "Shutdown at" setting; 0 on boards with one fan channel). Same field as upstream 1.1.3. The dashboard scales its VR bar to it; the auto-tuner stops climbing 5 °C below it.

Ping vs stratum response, per pool:
- `pingRtt` / `pingLoss`: ICMP echo to the pool's resolved IP (7 pings per round, one round a minute). Network only.
- `stratumRttMs`: `mining.submit` written → that pool's result (`last` + EWMA α = 1/8). Network plus the pool's own share handling, the same number AxeOS shows as "response time". Stratum V1 pairs each result with its submit by JSON-RPC `id`; V2 acks arrive in submit order and are paired in order. Empty until the pool answers its first share. The legacy `/api/system/info` reports the EWMA as `responseTime` (ms) for the same pool as `lastpingrtt`.

The `history` object is only present when `ts` query parameter is provided. It contains arrays of hashrate and temperature samples for charting.

Coinbase extras on each `coinbase.blockHeaders[]` entry (decoded from every job, V1 and V2):

```json
"outputs": 5, "payouts": 2,
"mergedMining": "AuxPoW (8 aux slots) + RSK",
"auxpow": { "in": "scriptSig", "slots": 8 },
"commitments": [
  { "type": "rsk", "len": 41, "tag": "RSKBLOCK:", "hex": "52534b424c4f434b3a000102030405060708090a" },
  { "type": "witness", "len": 36, "tag": "", "hex": "aa21a9ed..." }
]
```

- `auxpow` is present only when the AuxPoW magic `fabe6d6d` is found (scriptSig or an OP_RETURN). `slots` is the aux merkle size; the aux chains themselves are not identifiable from the coinbase.
- `commitments[]` lists every OP_RETURN output: `witness` (BIP141, normal), `auxpow`, `rsk` (`RSKBLOCK:`), `core` (`CORE`), `other`. `mergedMining` summarises everything except the witness commitment and is `""` for a coinbase that only pays out. Changes are logged by `stratum-manager`.

Chain check on each `coinbase.blockHeaders[]` entry:

```json
"chain": { "status": "bitcoin", "jobHeight": 973194, "bitcoinTip": 973193, "heightDelta": 0,
           "jobDifficulty": 1.406e14, "bitcoinDifficulty": 1.4058e14, "reason": "" }
```

`status` is `bitcoin` (job height within ±3 of tip + 1 and nBits difficulty within 2× of Bitcoin's), `plausible` (no fresh tip, difficulty at Bitcoin scale), `mismatch` (height or difficulty disagree, or difficulty below 1e13), or `unknown`. The tip comes from the miner's mempool fetch, which now refreshes every 60 s from boot. A switch to or from `mismatch` is logged by `stratum-manager`.

Found-block record:

```json
"foundBlockLog": [
  { "time": 1792990000, "uptime": 5400, "height": 973170, "netDiff": 1.4e14, "shareDiff": 1.5e14,
    "pool": "parasite.wtf", "protocol": "V1", "merged": "", "chain": "bitcoin" }
]
```

Newest first, last 8 kept in NVS. `time` is 0 if the clock was not set. A block is counted when a share beats its job's own nBits target, so `netDiff` tells mainnet from test networks. `POST /api/system/reset-found-blocks` clears the lifetime counter and this record.

`stratum.pools[]` always contains both pool configs in config order: index 0 = primary, index 1 = fallback (failover mode) or secondary (dual pool mode). `active` marks the pool that is currently mining — in failover mode exactly one entry is active (also reflected by `usingFallback`), in dual pool mode both are. In failover mode the session stats (`accepted`, `rejected`, `bestDiff`, `poolDifficulty`, `networkDifficulty`) are shared between both pools and reported on the active entry only.

A pool that mines from your own Bitcoin Core node (`protocol` 2, see [Bitcoin Core solo mining](BITCOIN_CORE.md)) also carries `gbt`:

```json
"gbt": {
  "active": true, "longPoll": true, "emptyJob": false,
  "height": 967720, "txCount": 3104, "fees": 1911587, "coinbaseValue": 314411587,
  "templateKb": 2412, "fetchMs": 3870, "templateAgeS": 312, "nodeAgeS": 0,
  "blocksSubmitted": 0, "blocksAccepted": 0, "lastBlock": "", "lastResult": "", "lastError": "",
  "payout": "bc1q..."
}
```

- `longPoll`: the node answers `waitfornewblock` (Core 29+); `false` means it is polled with `getbestblockhash` every 2 s.
- `emptyJob`: on a new block the miner switches at once to an empty block (coinbase only) while the full template is read; `height`/`txCount`/`fees` describe the template being mined.
- `fees`, `coinbaseValue`: satoshis (`coinbaseValue` = subsidy + fees, all paid to `payout`). `templateKb`: size of the template answer; `fetchMs`: how long reading it took.
- `templateAgeS`, `nodeAgeS`: seconds since the template was built / since the node last answered anything; `-1` before the first.
- `blocksSubmitted`/`blocksAccepted`, `lastBlock` (hash), `lastResult` (`accepted` or the node's reject reason): blocks sent with `submitblock`.
- `lastError`: why the last connection to the node ended (e.g. `401: wrong rpcuser:rpcpassword`, `403: call not allowed (rpcwhitelist)`).
- Shares are only sent to the node when they meet the network target (a block), so `accepted`/`rejected` and `stratumRttMs` stay at zero for such a pool, and `poolDifficulty` equals the network difficulty.

---

### Network

#### `GET /api/v2/network`

Bitcoin network data the miner fetches from its mempool endpoint (default or custom, see `mempoolUrl` in settings). The first request also keeps the fetcher refreshing every 60 s.

```json
{
  "updatedAgeSec": 42,
  "tipAgeSec": 42,
  "price": 81616,
  "blockHeight": 967719,
  "blocksToHalving": 82281,
  "netHash": 9.38e20,
  "netDifficulty": 1.32e14,
  "fastestFee": 2,
  "halfHourFee": 1,
  "hourFee": 1,
  "mempoolUrl": "https://mempool.space",
  "mempoolCustom": false
}
```

`updatedAgeSec` is `-1` until a fetch has succeeded. `tipAgeSec` is the age of the last tip height that actually arrived; the wrong-chain check compares job heights only while it is under 300 s and falls back to the difficulty tests otherwise. Tip and fees refresh every 60 s; price and network hashrate every 10 minutes, over one connection per cycle. `netHash` is H/s.

---

### Settings

#### `GET /api/v2/settings`

Full device configuration. Used by the Settings page.

```json
{
  "asicModel": "BM1370",
  "deviceModel": "NerdQAxe+",
  "version": "1.2.3",
  "can": { "hasExtension": false, "enabled": false },

  "frequency": 525,
  "coreVoltage": 1150,
  "vrFrequency": 500,
  "defaultFrequency": 490,
  "defaultCoreVoltage": 1150,
  "defaultVrFrequency": 500,
  "ecoFrequency": 400,
  "ecoCoreVoltage": 1100,
  "frequencyOptions": [400, 450, 490, 525, 550, 575, 600],
  "voltageOptions": [1000, 1050, 1100, 1150, 1200, 1250],

  "poolMode": 0,
  "poolBalance": 0,
  "stratumKeep": 1,
  "jobInterval": 3000,
  "stratumDifficulty": 1000,
  "pools": [
    {
      "url": "solo.ckpool.org",
      "port": 3333,
      "user": "bc1q...",
      "enonceSubscribe": false,
      "tls": false,
      "protocol": 0,
      "sv2AuthorityPubkey": "",
      "sv2ChannelType": 0,
      "coinbaseVerifyMode": 1,
      "coinbaseMaxFee": 3.0,
      "coinbaseVerifyForce": false
    },
    { }
  ],

  "fans": [
    {
      "label": "ASIC",
      "mode": 1,
      "manualSpeed": 75,
      "overheatTemp": 75,
      "pid": { "targetTemp": 55, "p": 5.0, "i": 0.1, "d": 1.0 }
    }
  ],
  "invertFanPolarity": 0,

  "hostname": "nerdqaxe",
  "ssid": "MyWiFi",

  "flipScreen": 0,
  "invertScreen": 0,
  "autoScreenOff": 0
}
```

`performance.hashRate1m/10m/1h/1d` ramp up from zero while a window fills (they are meant for graphs). `performance.windows[]` gives the real average over the time covered so far, with `full` once the whole window is covered.

Each `asics[]` entry also carries `freq` (MHz, that chip's clock: differs per chip while the auto-tuner trims), `errorHashRate` (GH/s lost to hardware errors, ASIC register 0x4C) and `errPct` (errors / (valid + errors) × 100). `shareExpPct` is the share of all shares the chip's clock should earn; `sharesZ` and `vsPeersPct` are computed against each chip's own clock. The top-level `tuner` object summarises the auto-tuner (`enabled`, `mode`, `state`, `blocker`, `base`, `voltage`, `phaseRemainingSec`, `lastEvent`).

#### Pool protocol

`pools[].protocol`: `0` Stratum V1, `1` Stratum V2, `2` Bitcoin Core (solo, getblocktemplate). For `2`, `url`/`port` are the node's RPC address, `user` is the payout address (a `.worker` suffix is ignored) and `password` is `rpcuser:rpcpassword`; `tls`, `enonceSubscribe` and the SV2 fields are ignored. Changing `protocol` takes effect after a restart. See [Bitcoin Core solo mining](BITCOIN_CORE.md).

#### Version rolling and core voltage

`vrFrequency` (Hz) is the rate at which each chip steps the rolled version field (register 0x10); the 16-bit field wraps every 65536 / f seconds. With `vrFrequencyAuto` (default on) each chip runs `vrFrequency × chip clock / vrReferenceFrequency` (the board's default clock), capped so the wrap time stays at least twice the job interval; per-chip values are in `asics[].vrFreq`. `power.coreVoltageActual` is the regulator reading smoothed over ~10 s (the raw value, `coreVoltageRaw`, moves in 1.95 mV steps); `coreVoltageSet` is the commanded mV.

#### Auto-tuner

`GET /api/v2/settings` includes `tuner` (`enabled`, `mode` 0 = max hashrate / 1 = efficiency, `freqMin`, `freqMax` MHz base clock, `voltMin`, `voltMax` mV, `fanCap` %, `tempLimit` °C hottest chip, `powerCap` W input) and `boardLimits` (`absMaxFrequency`, `absMinCoreVoltage`, `absMaxCoreVoltage`, `vrTripA`, `maxPowerW`, `asicCount`, `smallCoreCount`, `powerK` = measured core W / (MHz × V²), `inputOverheadW`). PATCH the same `tuner` object (any subset). While the tuner is enabled, `frequency` and `coreVoltage` in settings are the manual values it hands back to when disabled.

| Method | Endpoint | Description |
|---|---|---|
| `GET` | `/api/v2/tuner` | Status: `state` (off, waiting, warmup, settling, measuring, paused), `phaseRemainingSec`, `base`, `voltage`, `voltageMeasured`, `holds`, `plateau`, `railLimited`, `blocker`, `autoDisabled`, `window` {fan, power, temp}, `chips[]` {freq, trim, ratio, errPct, status 0 stable / 1 near limit / 2 unstable}, `lastGood` {base, voltage, trims[]}, `events[]` {ago s, text} newest first, `thresholds`, `board` (as `boardLimits`) |
| `POST` | `/api/v2/tuner/reset` | Forget the last proven point and plateau. `204 No Content` |

`absMaxFrequency` (MHz) and `absMaxCoreVoltage` (mV) are the board's hard limits; a PATCH above them is rejected.

#### `PATCH /api/v2/settings`

Update device configuration. All fields are optional — only provided fields are updated.

Accepts the same structure as `GET /api/v2/settings`. Pool settings use the `pools[]` array format.

**Request body** (example with subset of fields):

```json
{
  "hostname": "nerdqaxe",
  "ssid": "MyWiFi",
  "wifiPass": "secret",

  "frequency": 525,
  "coreVoltage": 1150,
  "stratumDifficulty": 1000,

  "poolMode": 0,
  "stratumKeep": 1,
  "pools": [
    {
      "url": "solo.ckpool.org",
      "port": 3333,
      "user": "bc1q...",
      "password": "x",
      "tls": false,
      "protocol": 0,
      "coinbaseVerifyMode": 1,
      "coinbaseMaxFee": 3.0,
      "coinbaseVerifyForce": false
    },
    {
      "url": "backup.pool.org",
      "port": 3333,
      "user": "bc1q..."
    }
  ],

  "fans": [
    {
      "mode": 1,
      "manualSpeed": 75,
      "overheatTemp": 75,
      "pid": { "targetTemp": 55, "p": 5.0, "i": 0.1, "d": 1.0 }
    }
  ],
  "invertFanPolarity": false,

  "flipScreen": false,
  "autoScreenOff": false,
  "canMaster": false
}
```

**Response**: `200 OK` (empty body). Device subsystems are automatically reloaded after saving.

---

### CAN Swarm

CAN bus extension for multi-board setups. The master board exposes these endpoints to manage connected nodes.

#### `GET /api/v2/can/nodes`

Returns fleet totals and an array of all CAN nodes. The master board is always `nodes[0]` with `isMaster: true`. Each node's `hashRate` is its **own** hashrate, not the combined fleet total.

```json
{
  "fleet": {
    "hashRate": 1200.0,
    "power": 30.0
  },
  "nodes": [
  {
    "id": 0,
    "mac": "B4:3A:45:A2:3E:44",
    "active": true,
    "foreign": false,
    "isMaster": true,
    "deviceModel": "NerdQAxe+",
    "version": "1.2.3",
    "hashRate": 600.0,
    "temp": 55.0,
    "vrTemp": 42.0,
    "power": 7.5,
    "current": 1500,
    "coreVoltageActual": 1150,
    "fanRpm": 3200,
    "fanRpm2": 2800,
    "fanSpeed": 72,
    "fanSpeed2": 65,
    "shutdown": false,
    "boardError": 0,
    "freeHeapInt": 120000,
    "frequency": 525,
    "coreVoltage": 1150,
    "flipScreen": false,
    "autoScreenOff": false,
    "asicTemps": [57.5, 58.0, 59.0, 58.5],
    "fans": [
      { "mode": 1, "manualSpeed": 75, "overheatTemp": 75, "targetTemp": 55, "rpm": 3200, "speedPerc": 72 }
    ]
  },
  {
    "id": 1,
    "mac": "AA:BB:CC:DD:EE:FF",
    "active": true,
    "foreign": false,
    "deviceModel": "NerdQAxe++",
    "version": "1.2.3",
    "hashRate": 600.0,
    "..."
  }
  ]
}
```

#### `PATCH /api/v2/can/nodes/{id}`

Update node configuration (slaves only, `id >= 1`). Requires OTP.

**Request body** (all fields optional):

```json
{
  "frequency": 525,
  "coreVoltage": 1150,
  "fans": [
    { "mode": 1, "manualSpeed": 75, "targetTemp": 55, "overheatTemp": 75 },
    { "mode": 3, "manualSpeed": 100, "targetTemp": 65, "overheatTemp": 80 }
  ],
  "flipScreen": false,
  "autoScreenOff": false
}
```

**Response**: `{"ok": true}`

#### `POST /api/v2/can/nodes/{id}/restart`

Restart a node (slaves only, `id >= 1`). Requires OTP.

**Response**: `{"ok": true}`

#### `POST /api/v2/can/nodes/{id}/shutdown`

Shutdown a node (slaves only, `id >= 1`). Stops mining until restarted. Requires OTP.

**Response**: `{"ok": true}`

#### `POST /api/v2/can/nodes/{id}/identify`

Trigger identification sequence on a node (slaves only, `id >= 1`). Requires OTP.

**Response**: `{"ok": true}`

#### `DELETE /api/v2/can/nodes/{id}`

Remove a node from the registry (slaves only, `id >= 1`). Requires OTP.

**Response**: `{"ok": true}`

---

## Legacy V1 Endpoints

These endpoints remain on v1 for backwards compatibility (Swarm discovery across devices with different firmware versions) or because they handle binary data.

| Method | Endpoint | Description |
|---|---|---|
| `GET` | `/api/system/info` | Full system info (used by Swarm page for remote device discovery) |
| `PATCH` | `/api/system` | Update system settings |
| `POST` | `/api/system/restart` | Restart device |
| `POST` | `/api/system/shutdown` | Shutdown device |
| `POST` | `/api/system/OTA` | Upload firmware binary |
| `POST` | `/api/system/OTAWWW` | Upload web UI binary |
| `POST` | `/api/system/OTA/github` | One-click GitHub OTA update |
| `GET` | `/api/system/OTA/github` | Get GitHub OTA update status |
| `GET` | `/api/swarm/info` | Get swarm device list |
| `PATCH` | `/api/swarm` | Update swarm configuration |

---
