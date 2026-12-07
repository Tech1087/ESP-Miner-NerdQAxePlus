#pragma once
// LCD screens styled after the web console (dark screen, amber/mint accents, Chakra Petch).
// Pure LVGL: no ESP-IDF or firmware dependencies, so it can be rendered on a host.
//
// Pages, cycled with button 1:
//   0 Dashboard  hashrate, % of expected, efficiency, chip temp and power rings, shares and best
//   1 ASICs      per-chip hashrate bars against the expected rate, temperature, clock and trim,
//                errors, hashrate vs the other chips, share count vs an even split (σ)
//   2 Tuner      state and countdown, running and proven point, what holds it, last window,
//                range, recent events
//   3 Pool       one pool: status, host, worker, difficulty, ping and stratum response, best
//                shares, network. Dual pool: both pools side by side
//   4 Power      input power, voltage, current, core voltage, fans, VR (scaled to its shutdown,
//                tuner cap marked), VR die sensor, chips (tuner limit marked)
//   5 Bitcoin    tip height, difficulty, network hashrate, halving, fees, solo odds, price

#include "lvgl.h"
#include "console_data.h"

LV_FONT_DECLARE(ui_font_chakra_sb40);
LV_FONT_DECLARE(ui_font_chakra_sb22);
LV_FONT_DECLARE(ui_font_chakra_md15);
LV_FONT_DECLARE(ui_font_chakra_md13);
LV_FONT_DECLARE(ui_font_chakra_sb11);

namespace console {

// web UI palette
static constexpr uint32_t C_SCREEN = 0x121211, C_WELL = 0x0d0d0c, C_LINE = 0x2a2a27, C_LINE_SOFT = 0x1f1f1d;
static constexpr uint32_t C_FG = 0xdcd8cf, C_DIM = 0x8a8b86, C_FAINT = 0x5d5e5a, C_STRIPE = 0x3a3a36;
static constexpr uint32_t C_AMBER = 0xe08a1e, C_MINT = 0x78d8c8, C_WARN = 0xe7c44a, C_CRIT = 0xef5b4c;

inline lv_color_t col(uint32_t hex) { return lv_color_hex(hex); }

// string helpers (also used by the driver for overlays)
void fmtThousands(char *buf, int len, uint64_t v);
void fmtSi(char *buf, int len, double v);             // 2.19M, 875K, 12.4G
void fmtSiUnit(char *buf, int len, double v, const char *unit); // "812 EH/s", "132 T"
void fmtHashrate(char *num, int nlen, char *unit, int ulen, float ghs); // "8.00","TH/s"
void fmtDuration(char *buf, int len, uint32_t sec);   // 4h 12m, 3d 4h, 52s

} // namespace console

class ConsoleUi {
  public:
    static constexpr int PAGE_COUNT = 6;
    enum Page { PAGE_DASH = 0, PAGE_ASICS, PAGE_TUNER, PAGE_POOL, PAGE_POWER, PAGE_CHAIN };

    // model "NerdQAxe++", asic "BM1370", version "v1.1.2"
    void init(const char *model, const char *asicModel, int asicCount, const char *version);

    lv_obj_t *splash1 = nullptr;
    lv_obj_t *splash2 = nullptr;
    lv_obj_t *portal = nullptr;
    lv_obj_t *page[PAGE_COUNT] = {};

    void setConnectStatus(const char *text);   // splash 2 status line
    void setPortal(const char *apSsid);        // setup screen: AP name + join QR code
    void update(const ConsoleData &d);         // all pages

    // shared look for overlays and the log screen
    static void styleScreen(lv_obj_t *scr);
    static lv_obj_t *panel(lv_obj_t *parent, int w, int h, uint32_t border);

  private:
    struct Header {
        lv_obj_t *dot = nullptr;
        lv_obj_t *status = nullptr;
    };
    struct Ring {
        lv_obj_t *arc = nullptr;
        lv_obj_t *value = nullptr;
    };
    struct Kv {
        lv_obj_t *key = nullptr;
        lv_obj_t *val = nullptr;
    };
    struct AsicCol {
        lv_obj_t *root = nullptr;
        lv_obj_t *flag = nullptr;
        lv_obj_t *value = nullptr;
        lv_obj_t *unit = nullptr;
        lv_obj_t *bar = nullptr;
        static constexpr int ROWS = 5;
        Kv rows[ROWS];
    };
    struct BarRow {
        lv_obj_t *bar = nullptr;
        lv_obj_t *val = nullptr;
    };

    char m_brand[80] = "";
    char m_asicModel[16] = "";
    int m_asicCount = 0;
    char m_version[24] = "";

    Header m_hdr[PAGE_COUNT];
    lv_obj_t *m_connect = nullptr;
    lv_obj_t *m_portalSsid = nullptr;
    lv_obj_t *m_qr = nullptr;
    lv_color_t *m_qrBuf = nullptr;

    // dashboard
    lv_obj_t *m_hrValue = nullptr, *m_hrUnit = nullptr, *m_hrAside = nullptr;
    lv_obj_t *m_hrLine1 = nullptr, *m_hrLine2 = nullptr;
    Ring m_ringTemp, m_ringPower;
    lv_obj_t *m_ringTempCap = nullptr;
    lv_obj_t *m_cell[4] = {};
    lv_obj_t *m_notice = nullptr;

    // asics
    AsicCol m_asic[ConsoleData::MAX_ASICS];
    lv_obj_t *m_asicAside = nullptr;
    lv_obj_t *m_tunerLine = nullptr; // boards with more than 4 chips (no room for 5 rows)

    // tuner
    lv_obj_t *m_tunAside = nullptr;
    lv_obj_t *m_tunFreq = nullptr, *m_tunFreqU = nullptr, *m_tunMv = nullptr, *m_tunMvU = nullptr, *m_tunMeas = nullptr;
    Kv m_tun[3];
    static constexpr int TUN_EVENTS = 3;
    lv_obj_t *m_tunEvAge[TUN_EVENTS] = {}, *m_tunEvText[TUN_EVENTS] = {};

    // pool: one layout per mode, the other hidden
    lv_obj_t *m_poolSingle = nullptr, *m_poolDual = nullptr;
    Kv m_pool[8];
    Kv m_best[3];
    Kv m_net[3];
    lv_obj_t *m_poolAside = nullptr;
    struct DualCol {
        lv_obj_t *title = nullptr;
        lv_obj_t *host = nullptr;
        Kv rows[6];
    } m_dual[2];
    lv_obj_t *m_dualNet = nullptr;

    // power
    static constexpr int PWR_ROWS = 9;
    BarRow m_pwr[PWR_ROWS];
    lv_obj_t *m_pwrKey[PWR_ROWS] = {};

    // chain
    lv_obj_t *m_tip = nullptr;
    Kv m_chain[4];
    lv_obj_t *m_fee[3] = {};
    Kv m_odds[3];

    lv_obj_t *newScreen();
    lv_obj_t *layer(lv_obj_t *scr); // transparent full-screen container (pool page modes)
    void header(lv_obj_t *scr, int idx, const char *title);
    lv_obj_t *section(lv_obj_t *parent, int x, int y, const char *title);
    lv_obj_t *vline(lv_obj_t *parent, int x, int y, int h, uint32_t color);
    lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, int x, int y, const char *text);
    Kv kv(lv_obj_t *parent, int x, int y, int w, const char *key);
    Ring ring(lv_obj_t *parent, int x, int y, int size, uint32_t color);
    lv_obj_t *tickBar(lv_obj_t *parent, int x, int y, int w, int h);
    lv_obj_t *hline(lv_obj_t *parent, int x, int y, int w, uint32_t color);
    void brand(lv_obj_t *parent, const lv_font_t *font, int letterSpace, lv_align_t align, int x, int y);

    void buildSplash();
    void buildPortal();
    void buildDash();
    void buildAsics();
    void buildTuner();
    void buildPool();
    void buildPower();
    void buildChain();

  public:
    // tick bar value 0..1000, fill colour, optional marker (0..1000, < 0 = none)
    static void setTickBar(lv_obj_t *bar, int permille, uint32_t fill, int markPermille = -1);
};
