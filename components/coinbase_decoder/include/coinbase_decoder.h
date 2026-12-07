/*
 * Coinbase transaction decoder for Bitcoin mining firmware.
 * Extracts block height, scriptsig (miner tag), and transaction outputs
 * from stratum mining.notify coinbase data.
 */

#ifndef COINBASE_DECODER_H
#define COINBASE_DECODER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_SCRIPTSIG_LEN 256

/* Bitcoin Script Opcodes */
#define OP_0            0x00
#define OP_PUSHDATA_20  0x14
#define OP_PUSHDATA_32  0x20
#define OP_1            0x51
#define OP_RETURN       0x6a
#define OP_DUP          0x76
#define OP_EQUAL        0x87
#define OP_EQUALVERIFY  0x88
#define OP_HASH160      0xa9
#define OP_CHECKSIG     0xac

/* BIP-110 signaling: version bit 4 */
#define BIP110_SIGNAL_BIT 4
#define BIP110_SIGNAL_EXPIRY_BLOCK 965664

/* Commitments found in the coinbase besides the payouts.
 *
 * AuxPoW (Namecoin-style merged mining, also used by Syscoin, Elastos, Fractal and others):
 *   magic fa be 6d 6d, 32-byte aux merkle root, 4-byte merkle size, 4-byte merkle nonce,
 *   normally in the coinbase scriptSig. The merkle root only commits to the aux block hashes,
 *   so the chains themselves cannot be named from the coinbase; the merkle size gives the
 *   number of aux-chain slots.
 * OP_RETURN outputs are classified by their data prefix. */
#define CB_MAX_COMMITMENTS 6
#define CB_AUXPOW_MAGIC "\xfa\xbe\x6d\x6d"

typedef enum {
    CB_COMMIT_WITNESS = 1, /* BIP141 witness commitment (aa21a9ed) - every segwit block has one */
    CB_COMMIT_AUXPOW  = 2, /* AuxPoW merged-mining commitment carried in an OP_RETURN */
    CB_COMMIT_RSK     = 3, /* "RSKBLOCK:" + 32-byte hash - Rootstock merged mining */
    CB_COMMIT_CORE    = 4, /* "CORE" - Core DAO delegation */
    CB_COMMIT_OTHER   = 5, /* anything else */
} cb_commit_type_t;

typedef struct {
    uint8_t type;      /* cb_commit_type_t */
    uint8_t data_len;  /* bytes of pushed data */
    char tag[17];      /* printable prefix of the data, e.g. "RSKBLOCK:" */
    char hex[41];      /* first 20 data bytes as hex */
} cb_commitment_t;

typedef enum { CB_AUXPOW_NONE = 0, CB_AUXPOW_SCRIPTSIG = 1, CB_AUXPOW_OUTPUT = 2 } cb_auxpow_where_t;

/**
 * Result of processing a mining notification's coinbase data.
 */
typedef struct {
    double network_difficulty;
    uint32_t block_height;
    char scriptsig[MAX_SCRIPTSIG_LEN];
    uint64_t total_value_satoshis;
    uint64_t user_value_satoshis;
    bool bip54_signaling;
    bool bip110_signaling;

    /* merged mining / extra commitments */
    uint8_t auxpow_where;          /* cb_auxpow_where_t */
    uint32_t auxpow_merkle_size;   /* aux-chain slots; 0 if the fields after the magic were cut off */
    uint32_t auxpow_merkle_nonce;
    uint8_t num_outputs;
    uint8_t num_payouts;           /* outputs carrying value */
    uint8_t num_commitments;
    cb_commitment_t commitments[CB_MAX_COMMITMENTS];
} coinbase_result_t;

/**
 * Process coinbase data from a mining.notify notification.
 *
 * This is a self-contained C function that takes the raw coinbase fields
 * from stratum, without depending on the C++ stratum_api.h header.
 *
 * @param coinbase_1        Hex string of coinbase part 1 (before extranonces)
 * @param coinbase_2        Hex string of coinbase part 2 (after extranonces)
 * @param block_version     Block version from mining.notify
 * @param nbits             nBits/target from mining.notify
 * @param extranonce1       Hex string of extranonce1
 * @param extranonce2_len   Length of extranonce2 in bytes
 * @param user_address      User's payout address (for output matching), may be NULL
 * @param result            Output: decoded result
 * @return ESP_OK on success
 */
esp_err_t coinbase_process(const char *coinbase_1,
                           const char *coinbase_2,
                           uint32_t block_version,
                           uint32_t nbits,
                           const char *extranonce1,
                           int extranonce2_len,
                           const char *user_address,
                           coinbase_result_t *result);

#ifdef __cplusplus
}
#endif

#endif /* COINBASE_DECODER_H */
