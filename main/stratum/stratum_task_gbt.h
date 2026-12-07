#pragma once
// Solo mining against your own Bitcoin Core node (getblocktemplate), selected as the pool's
// protocol "Bitcoin Core (solo)". Ported from nerd-os-rs 2.0.0-test.1; the loop and the
// block building are in gbt_client / gbt_core (host-tested against a real bitcoind).
//
// Each template is handed to the job pipeline as a Stratum V1 mining.notify (coinbase
// halves, merkle branches, extranonce), so the ASIC side, the coinbase check, the
// dashboard and the LCD work unchanged. Shares at the network difficulty are checked here
// and, if they are a block, streamed to the node with submitblock by a submitter task.

#include <mutex>
#include <string>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "gbt_client.h"
#include "stratum_task.h"

class StratumTaskGbt : public StratumTaskBase {
    friend StratumManager;

  public:
    // what the dashboard shows for a Bitcoin Core pool
    struct Status {
        bool active = false;          // the loop is running against the node
        bool longPoll = false;        // waitfornewblock (else polling getbestblockhash)
        bool emptyJob = false;        // mining the empty job while the template is read
        uint32_t height = 0;          // height of the block being mined
        uint32_t txCount = 0;
        uint64_t fees = 0;            // sat in the template
        uint64_t coinbaseValue = 0;   // sat
        uint32_t templateKb = 0;
        uint32_t fetchMs = 0;         // how long the last template took to read
        int64_t templateUs = 0;       // esp_timer time of the last template
        int64_t nodeUs = 0;           // last answer from the node
        uint32_t blocksSubmitted = 0, blocksAccepted = 0;
        char lastBlock[65] = "";      // hash of the last submitted block
        char lastResult[64] = "";     // the node's answer to it
        char lastError[96] = "";      // why the connection last ended
        char payout[96] = "";
    };
    Status getStatus();

    StratumTaskGbt(StratumManager *manager, int index);

  protected:
    // the base task connects a transport before the protocol loop; the node is reached with
    // one HTTP request per call, so this one only keeps the resolved address
    class NodeAddress : public StratumTransport {
      public:
        NodeAddress() : StratumTransport(false) {}
        bool connect(const char *host, const char *ip, uint16_t port) override;
        int send(const void *, size_t) override { return -1; }
        int recv(void *, size_t) override { return -1; }
        bool isConnected() override { return true; }
        void close() override {}
        char ip[48] = "";
        uint16_t port = 0;
    } m_node;

    gbt::Session m_session;
    std::mutex m_statusMutex;
    Status m_status;
    std::string m_credentials;

    QueueHandle_t m_submitQueue = nullptr;
    static void submitterWrapper(void *p);
    void submitter();

    void protocolLoop() override;
    void submitShare(const char *jobid, const char *extranonce_2, const uint32_t ntime, const uint32_t nonce,
                     const uint32_t version_rolled, const uint32_t version_base) override;
    StratumTransport *selectTransport() override { return &m_node; }

    class Hooks;
    friend class Hooks;
};
