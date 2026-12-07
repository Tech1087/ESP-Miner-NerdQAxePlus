# Solo mining from your own Bitcoin Core node

Pool protocol **Bitcoin Core (solo)** lets the miner build blocks itself from your own node with
`getblocktemplate`. There is no pool between you and the network: the block template, the
transactions and the coinbase come from your node, and the whole block reward (subsidy + fees)
is paid to your address. Ported from nerd-os-rs 2.0.0-test.1.

## What the node needs

- **Bitcoin Core 29 or newer**, fully synced (a pruned node is fine, a wallet is not needed).
  Older versions still work, but are polled every 2 s instead of long-polled and don't get the
  instant empty job on a new block.
- **RPC reachable on your LAN.** By default Core only listens on 127.0.0.1.
- **A user/password login** (`rpcauth`). The cookie file login doesn't work, because the miner
  can't read a file on the node.

### bitcoin.conf

```ini
server=1

# listen on the node's LAN address as well as localhost
rpcbind=127.0.0.1
rpcbind=192.168.1.10          # the node's own LAN IP
rpcallowip=127.0.0.1
rpcallowip=192.168.1.50      # the miner's IP (or 192.168.1.0/24 for the whole LAN)

# a login just for the miner: create it with share/rpcauth/rpcauth.py (see below)
rpcauth=nerdqx:<salt>$<hash>

# the miner's login may only call these five; everything else is refused
rpcwhitelist=nerdqx:getblocktemplate,submitblock,waitfornewblock,getbestblockhash,getmininginfo
rpcwhitelistdefault=0          # other rpcauth users keep full access
```

Restart bitcoind after editing.

To make the `rpcauth` line, run the script that ships with Bitcoin Core (in the source tree,
`share/rpcauth/rpcauth.py`):

```sh
python3 share/rpcauth/rpcauth.py nerdqx
```

It prints the `rpcauth=nerdqx:…` line for bitcoin.conf and the password. Keep the password: it
goes into the miner's settings.

If a node package manages bitcoin.conf for you (Umbrel, Start9, myNode, RaspiBlitz …), use the
RPC user, password and port it shows, and allow the miner's IP in its settings. Without a
whitelist that login can do anything on the node (including wallet calls), so add one if the
package allows it.

## Alternative: keep the node on its cookie login (gbt-proxy)

Instead of an `rpcauth` user, `tools/gbt-proxy/install-gbt-proxy.sh` installs a small bridge on
the node: bitcoind's RPC stays on localhost with its cookie, and the miner talks to the bridge
(`<node LAN IP>:8335`) with its own login. The bridge passes on only the five calls above, only
for the miner's IP, and re-reads the cookie on every call (so a bitcoind restart needs nothing).
Bitcoin Core's IPC socket (Mujina) is not touched.

```sh
sudo bash install-gbt-proxy.sh               # prints the miner settings at the end
sudo bash install-gbt-proxy.sh --uninstall
```

It also removes the `rpcauth`/`rpcwhitelist`/`rpcbind` lines of the direct setup from
bitcoin.conf (backup kept), opens the port in ufw for the miner only and runs as a hardened
systemd service. The miner can't reach Core's IPC socket itself: it is a local Unix socket with
no login, so it must not be put on the network.

## Miner settings

Settings → Pools → pick the pool → Protocol **Bitcoin Core (solo)**:

| Field | Value |
| --- | --- |
| Node address | the node's LAN IP or host name, e.g. `192.168.1.10` |
| RPC port | `8332` (mainnet; 48332 testnet4, 38332 signet, 18443 regtest) |
| Payout address | your address: `bc1q…`, `bc1p…`, `1…` or `3…` (a `.worker` suffix is ignored) |
| RPC login | `nerdqx:<password>` — user and password joined by a colon |

Save and restart (a protocol change takes effect after a restart). It can also be the fallback
pool, or one of the two pools in dual pool mode.

The coinbase carries `/NerdQX/` after the block height, so a block you find is tagged with your
board's model.

## What you see

Dashboard → Pool, and the Pool page on the screen:

- **Status**: `mining` the template, or `empty job` for the moment between a new block and
  the new template; when the node can't be used the screen shows a short reason
  (`login refused`, `call refused`, `no answer`, …) and the web page the full one.
- **Node**: address and whether it is long-polled (`waitfornewblock`) or polled.
- **Height, transactions, size, fees, block reward** of the template being mined.
- **Template age · read in**: how old the template is and how long it took to read (a full
  mainnet template is a few MB; expect a few seconds over Wi-Fi).
- **Blocks submitted · accepted** and the node's answer to the last one.
- **Pool difficulty** equals the network difficulty: only a share that is a block goes to the
  node, so there are no accepted/rejected shares and no stratum response time. The best share
  still shows how close you came.

The log says what happens, e.g.

```
GBT: template for height 967720 with 3104 transactions (2412 kB, fees 1911587 sat) in 3870 ms, job 12
GBT: empty job 13 for height 967721 until the template is read
GBT: BLOCK FOUND 0000000000000000000… at height 967721, submitting to the node
GBT: block 0000000000000000000… accepted by the node (1843211 bytes in 2310 ms)
```

## How it works

1. Waits for a new block with `waitfornewblock` (or asks `getbestblockhash` every 2 s).
2. On a new block it hands the chips an empty block at once (from `getmininginfo`: height,
   bits), so no hashing is wasted on the old tip, then reads the full template with
   `getblocktemplate` (rules segwit) as it arrives.
3. One template per block: transactions that arrive later go into the next block's template.
   This keeps one template in memory and the Wi-Fi quiet; the fees missed are small.
4. Each template becomes an ordinary Stratum V1 job (coinbase halves, merkle branches,
   extranonce, version rolling 0x1fffe000), so the chips, the coinbase check, the dashboard and
   the screen work the same as with a pool.
5. A nonce that meets the network target is turned into the full block and sent with
   `submitblock`.

## Security

- The login travels base64-encoded over plain HTTP on your LAN, the same as any RPC client.
  Use a separate `rpcauth` user with the whitelist above, so this login can't touch a wallet.
- Allow only the miner's IP with `rpcallowip`. Don't forward the RPC port to the internet.

## Tested

- Against Bitcoin Core 32.1 on regtest: blocks with 0 to 300 transactions, witness commitment,
  bech32 (P2WPKH), bech32m (P2TR) and legacy (P2PKH) payouts, version rolling, the empty job on
  a new block. Every block was accepted and in the best chain, with the coinbase paying subsidy
  + fees exactly to the payout address and carrying the tag; the five whitelisted calls are
  enough and other calls are refused.
- Header hashes of the firmware's own job path (mining.cpp) and of the block builder match.
- Not yet: a mainnet block (that takes luck), and running on the board against a mainnet node.
