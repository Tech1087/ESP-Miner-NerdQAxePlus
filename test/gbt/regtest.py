# Drives the e2e harness against a regtest bitcoind and checks what the node accepted.
import json, os, shutil, subprocess, sys, time
S = os.path.dirname(os.path.abspath(__file__)); B = os.environ.get("BITCOIN_BIN", "/usr/local/bin")  # folder with bitcoind and bitcoin-cli (Core 29+)
D = os.path.join(S, "regtest-data"); PORT = 18543
CONF = f"""regtest=1
server=1
listen=0
fallbackfee=0.0002
[regtest]
rpcport={PORT}
rpcbind=127.0.0.1
rpcallowip=127.0.0.1
rpcauth=miner:1e9134716dfdb93a5a4b75c80f829982$6b6b1ebf092f28edacffc3a5478e59279240017eb0a813e42cee2547d59e763c
rpcauth=admin:b4f4dc2923702d03d6a31b4eb2ad5c91$231338ac649e35d25e9fc8b3f76899254b6a1dac615885303abd47072cc1c0ef
rpcwhitelist=miner:getblocktemplate,submitblock,waitfornewblock,getbestblockhash,getmininginfo
rpcwhitelistdefault=0
"""
def cli(*a, wallet=None):
    cmd = [f"{B}/bitcoin-cli", f"-datadir={D}", "-regtest", "-rpcuser=admin", "-rpcpassword=adminpass123"] + ([f"-rpcwallet={wallet}"] if wallet else []) + [str(x) for x in a]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode: raise RuntimeError(f"{a}: {r.stderr.strip()}")
    out = r.stdout.strip()
    try: return json.loads(out)
    except Exception: return out
fails = 0
def check(name, ok):
    global fails; print(("PASS " if ok else "FAIL ") + name); fails += 0 if ok else 1

shutil.rmtree(D, ignore_errors=True); os.makedirs(D)
open(os.path.join(D, "bitcoin.conf"), "w").write(CONF)
node = subprocess.Popen([f"{B}/bitcoind", f"-datadir={D}"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    for _ in range(100):
        try: cli("getblockcount"); break
        except Exception: time.sleep(0.2)
    print("Bitcoin Core", cli("getnetworkinfo")["subversion"])
    cli("createwallet", "w")
    fund = cli("getnewaddress", wallet="w")
    cli("generatetoaddress", 110, fund)
    # many confirmed coins, so hundreds of independent transactions can be queued
    outs = {cli("getnewaddress", wallet="w"): 0.5 for _ in range(600)}
    cli("sendmany", "", json.dumps(outs), wallet="w")
    cli("generatetoaddress", 1, fund)
    # the whitelist really applies: the miner may not call anything else
    r = subprocess.run([f"{B}/bitcoin-cli", f"-datadir={D}", "-regtest", "-rpcuser=miner", "-rpcpassword=minerpass123", "getblockcount"], capture_output=True, text=True)
    check("whitelist refuses other calls for the miner user", r.returncode != 0)

    def add_txs(n, kinds=("bech32", "bech32m", "legacy", "p2sh-segwit")):
        for i in range(n):
            cli("sendtoaddress", cli("getnewaddress", "", kinds[i % len(kinds)], wallet="w"), "0.0%03d1" % (i % 900 + 1), wallet="w")

    def run_e2e(payout, mode, txs_between):
        add_txs(txs_between[0]) if txs_between else None
        p = subprocess.Popen([os.path.join(S, "e2e"), "127.0.0.1", str(PORT), "miner:minerpass123", "-", payout, mode],
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        hashes = []; k = 1; trig = False
        t0 = time.time()
        while True:
            line = p.stdout.readline()
            if not line: break
            print("   " + line.rstrip())
            if line.startswith("BLOCKHASH"): hashes.append(line.split()[1])
            if line.startswith("WAITING_FOR_TXS"):
                add_txs(txs_between[k] if k < len(txs_between) else 5); k += 1
                p.stdin.write("\n"); p.stdin.flush()
            if mode == "empty" and not trig and "template for height" in line:
                # a block from elsewhere: the loop must hand out the empty job at once
                time.sleep(0.5); cli("generatetoaddress", 1, fund); trig = True
        return p.wait(), hashes

    for payout_kind, mode, txs in [("bech32", "full", [30, 300, 2]), ("bech32m", "full", [7, 1]), ("legacy", "full", [3, 2]), ("bech32", "empty", [5])]:
        if mode == "empty":
            # regtest blocks made in a burst carry times ahead of the clock (each must be past the
            # median of the last 11), so the empty job's time (template time + seconds since) can
            # land on the median; mainnet's median is about an hour behind. Let the clock catch up.
            ahead = cli("getblockheader", cli("getbestblockhash"))["time"] - time.time()
            print(f"   chain time ahead of the clock by {ahead:.0f} s")
            if ahead > -3: time.sleep(ahead + 3)
        payout = cli("getnewaddress", "", payout_kind, wallet="w")
        print(f"--- payout {payout_kind} {payout}, mode {mode}")
        mem_before = cli("getmempoolinfo")["size"]
        rc, hashes = run_e2e(payout, mode, txs)
        check(f"{payout_kind}/{mode}: harness ok", rc == 0)
        for h in hashes:
            blk = cli("getblock", h, 2)
            cb = blk["tx"][0]; out = cb["vout"][0]
            fees = sum(int(round(t["fee"] * 1e8)) for t in blk["tx"][1:])
            sub = 5000000000 >> (blk["height"] // 150)
            on_chain = cli("getblockhash", blk["height"]) == h
            check(f"  block {blk['height']} in the best chain", on_chain)
            check(f"  block {blk['height']}: coinbase pays {int(round(out['value']*1e8))} = subsidy {sub} + fees {fees} to the payout", int(round(out["value"]*1e8)) == sub + fees and out["scriptPubKey"].get("address") == payout)
            check(f"  block {blk['height']}: tag /NerdQX/ in the scriptSig", bytes.fromhex(cb["vin"][0]["coinbase"]).find(b"/NerdQX/") > 0)
            check(f"  block {blk['height']}: {len(blk['tx'])-1} transactions, witness commitment {'yes' if len(cb['vout'])>1 else 'no'}", (len(cb["vout"]) > 1) == (len(blk["tx"]) > 1) or len(blk["tx"]) == 1)
        if mode == "full" and len(hashes) == len(txs):
            # one template per block: transactions queued after a block go into the block after next
            n = [len(cli("getblock", h, 1)["tx"]) - 1 for h in hashes]
            check(f"  queued transactions mined (per block {n}; queued {txs})", n[0] >= txs[0] and n[-1] >= txs[-2])
        if mode == "empty" and hashes:
            check("  empty job block has only the coinbase", len(cli("getblock", hashes[0], 1)["tx"]) == 1)
finally:
    node.terminate(); node.wait()
print("FAILS", fails)
sys.exit(1 if fails else 0)
