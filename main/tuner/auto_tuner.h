#pragma once
// ESP side of the auto-tuner: feeds tuner::Core with board telemetry every power-management tick
// (2 s), applies its decisions in a safe order and keeps the settings and last proven point in NVS.

#include <pthread.h>

#include "ArduinoJson.h"
#include "tuner_core.h"

class Board;

class AutoTuner {
  public:
    void init(Board *board);
    // (re)read the settings; called at boot and after a settings PATCH
    void loadConfig();
    // called from the power-management loop with its lock held
    void tick();
    // true while the tuner owns clocks and core voltage (the manual-settings path must stay out)
    bool ownsClocks() const { return m_owns; }
    void forgetLearned();
    void statusJson(JsonObject out);
    void settingsJson(JsonObject out);
    // board's hard limits and an electrical estimate, for the Settings note
    void boardLimitsJson(JsonObject out);

    // short status for the LCD (strings are static)
    struct Summary {
        bool enabled = false;
        const char *state = "";
        float base = 0;
        uint16_t mv = 0;
        const char *blocker = "";
    };
    Summary summary();

    // the LCD tuner page (copied under the tuner lock; event texts are copies)
    struct LcdStatus {
        static constexpr int MAX_EVENTS = 6;
        bool enabled = false, autoDisabled = false;
        uint8_t mode = 0;
        const char *state = "";
        int phaseLeftSec = 0;
        float base = 0;
        int mv = 0, mvMeasured = 0;
        bool goodValid = false;
        float goodBase = 0;
        int goodMv = 0;
        const char *blocker = "";
        float wFan = 0, wPin = 0, wTemp = 0;
        uint16_t freqMin = 0, freqMax = 0, voltMin = 0, voltMax = 0;
        uint8_t tempLimit = 0, vrTempLimit = 0;
        int eventCount = 0;
        struct {
            uint32_t agoSec;
            char text[80]; // same size as tuner::Event::text
        } ev[MAX_EVENTS];
    };
    void lcdStatus(LcdStatus &out);

  private:
    Board *m_board = nullptr;
    tuner::Core m_core;
    pthread_mutex_t m_mutex = PTHREAD_MUTEX_INITIALIZER;
    bool m_owns = false;
    bool m_begun = false;
    int64_t m_lastPersistUs = 0;

    tuner::Limits limits();
    tuner::Point running();
    tuner::Point loadGood();
    void saveGood(const tuner::Point &p);
    bool apply(const tuner::Point &target, tuner::Point &actual);
    void release();
};

extern AutoTuner AUTO_TUNER;
