# Bitcoin Core (getblocktemplate) tests, run on a PC

`gbt_core` and `gbt_client` are plain C++17, so they are tested off the board.

```sh
cd test/gbt
W=../..
# unit tests: hashing, addresses, merkle, coinbase, parser, ported nerd-os-rs vectors
g++ -std=c++17 -O2 -include cmath -Ishim -I$W/main/stratum -I$W/main -I$W/components/arduinojson \
    unit.cpp $W/main/stratum/gbt_core.cpp $W/main/stratum/gbt_client.cpp -o unit -lpthread && ./unit

# end to end against a regtest bitcoind: the real client loop, the firmware's job/header
# path (components/bm1397/mining.cpp), CPU-mined blocks, submitblock
g++ -std=c++17 -O2 -include cmath -Ishim -I$W/main/stratum -I$W/main -I$W/components/bm1397/include \
    -I$W/components/arduinojson e2e.cpp $W/main/stratum/gbt_core.cpp $W/main/stratum/gbt_client.cpp \
    $W/components/bm1397/mining.cpp $W/components/bm1397/mining_utils.cpp -o e2e -lpthread
BITCOIN_BIN=/path/to/bitcoin/bin python3 regtest.py   # ends with "FAILS 0"
```

regtest.py starts its own regtest node (port 18543, data in ./regtest-data) with the same
rpcauth + rpcwhitelist setup as docs/BITCOIN_CORE.md, and checks every block: in the best chain,
coinbase = subsidy + fees to the payout, the /NerdQX/ tag, the witness commitment.
