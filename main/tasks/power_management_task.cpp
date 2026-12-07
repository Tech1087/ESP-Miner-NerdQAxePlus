#include <algorithm>
#include <math.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "mining.h"
#include "periodic.hpp"

#include "boards/board.h"
#include "fan_controller.h"
#include "tuner/auto_tuner.h"
#include "global_state.h"
#include "nvs_config.h"
#include "serial.h"

#define POLL_RATE 2000

static const char *TAG = "power_management";

// #define MEASURE_LOOP_TIME

PowerManagementTask::PowerManagementTask()
{
    m_mutex = xSemaphoreCreateRecursiveMutex();
}

void PowerManagementTask::taskWrapper(void *pvParameters)
{
    PowerManagementTask *powerManagementTask = (PowerManagementTask *) pvParameters;
    powerManagementTask->task();
}

void PowerManagementTask::restart()
{
    ESP_LOGW(TAG, "Shutdown requested ...");
    // stops the main task
    lock();

    ESP_LOGW(TAG, "HW lock acquired!");
    // shutdown asics and LDOs before reset
    shutdown();

    ESP_LOGW(TAG, "restart");
    esp_restart();

    // unreachable
    unlock();
}

void PowerManagementTask::shutdown()
{
    lock();
    if (m_board) {
        m_shutdown = true;
        m_board->shutdown();
    }
    unlock();
}

uint16_t PowerManagementTask::getFanRPM(int channel)
{
    return m_fanController.getRPM(channel);
}

void PowerManagementTask::checkCoreVoltageChanged()
{
    uint16_t core_voltage = m_board->getAsicVoltageMillis();

    if (core_voltage != m_lastCoreVoltage) {
        ESP_LOGI(TAG, "setting new vcore voltage to %umV", core_voltage);
        m_board->setVoltage((float) core_voltage / 1000.0);
        m_lastCoreVoltage = core_voltage;
    }
}

void PowerManagementTask::checkAsicFrequencyChanged()
{
    uint16_t asic_frequency = m_board->getAsicFrequency();

    if (asic_frequency != m_lastAsicFrequency) {
        ESP_LOGI(TAG, "setting new asic frequency to %uMHz", asic_frequency);
        if (!m_board->setAsicFrequency((float) asic_frequency)) {
            ESP_LOGE(TAG, "pll setting not found for %uMHz", asic_frequency);
        }
        m_lastAsicFrequency = asic_frequency;
    }
}

// Version rolling: each chip steps the rolled version field (16 bits, 65536 values) at this rate.
// Two rules:
//  - wrap-around (65536 / f) must stay well above the job interval, or a chip repeats versions inside
//    one job (duplicate work): f <= 65536 / (2 * job interval)
//  - a faster clock gets through more hashes per version; to keep the work per version where the saved
//    setting has it, f scales with the chip's clock relative to the board's default clock
uint32_t PowerManagementTask::vrFrequencyFor(float clockMhz)
{
    uint32_t base = m_board->getVrFrequency();
    if (base == 0) return 0;
    float f = (float) base;
    const float ref = (float) m_board->getDefaultAsicFrequency();
    if (Config::getTunerU16(NVS_CONFIG_VR_AUTO, 1) && ref > 0 && clockMhz > 0) {
        f = (float) base * clockMhz / ref;
    }
    const int jobMs = m_board->getAsicJobIntervalMs() > 0 ? m_board->getAsicJobIntervalMs() : 500;
    const float cap = 65536.0f / (2.0f * (float) jobMs / 1000.0f);
    if (f > cap) f = cap;
    if (f < 1000.0f) f = 1000.0f;
    return (uint32_t) lroundf(f);
}

void PowerManagementTask::checkVrFrequencyChanged()
{
    Asic *asic = m_board->getAsics();
    if (!asic || !m_board->isInitialized()) {
        return;
    }
    const int n = m_board->getAsicCount() < 16 ? m_board->getAsicCount() : 16; // Asic::MAX_CHIPS
    bool changed = false;
    for (int i = 0; i < n; i++) {
        const uint32_t want = vrFrequencyFor(m_board->getChipFrequency(i));
        const uint32_t have = asic->getChipVrFrequency((uint8_t) i);
        // rewrite only on a real change (> 0.5%), clock steps are 6.25 MHz
        if (want && (have == 0 || (want > have ? want - have : have - want) * 200 > have)) {
            asic->setChipVrFrequency((uint8_t) i, want);
            changed = true;
        }
    }
    if (changed) {
        char buf[96];
        int off = 0;
        for (int i = 0; i < n && off < (int) sizeof(buf) - 12; i++) {
            off += snprintf(buf + off, sizeof(buf) - off, "%s%lu", i ? " / " : "", (unsigned long) asic->getChipVrFrequency((uint8_t) i));
        }
        ESP_LOGI(TAG, "version rolling per chip: %s Hz (saved %lu Hz at %d MHz)", buf, (unsigned long) m_board->getVrFrequency(),
                 m_board->getDefaultAsicFrequency());
    }
}


void PowerManagementTask::logChipTemps()
{
    size_t offset = 0;

    // no chip temp to report
    if (m_board->getMaxChipTemp() == 0.0f) {
        return;
    }

    // Iterate through each ASIC and append its count to the log message
    for (int i = 0; i < m_board->getAsicCount(); i++) {
        offset += snprintf(m_logBuffer + offset, sizeof(m_logBuffer) - offset, "%.2f°C / ", m_board->getChipTemp(i));
    }
    if (offset >= 2) {
        m_logBuffer[offset - 2] = 0; // remove trailing slash
    }

    ESP_LOGI(TAG, "chip temperatures: %s", m_logBuffer);
}

void PowerManagementTask::create_job_timer(TimerHandle_t xTimer)
{
    // Retrieve 'this' pointer from timer ID
    PowerManagementTask *task = (PowerManagementTask *) pvTimerGetTimerID(xTimer);
    if (!task) {
        return;
    }
    task->trigger();
}

void PowerManagementTask::trigger()
{
    pthread_mutex_lock(&m_loop_mutex);
    pthread_cond_signal(&m_loop_cond);
    pthread_mutex_unlock(&m_loop_mutex);
}

bool PowerManagementTask::startTimer()
{
    // Create the timer
    m_timer = xTimerCreate(TAG, pdMS_TO_TICKS(POLL_RATE), pdTRUE, (void *) this, create_job_timer);

    if (m_timer == NULL) {
        ESP_LOGE(TAG, "Failed to create timer");
        return false;
    }

    // Start the timer
    if (xTimerStart(m_timer, 0) != pdPASS) {
        ESP_LOGE(TAG, "Failed to start timer");
        return false;
    }
    return true;
}

void PowerManagementTask::readAndPublishPowerTelemetry()
{
    if (!m_board->isBuckInitialized()) {
        return;
    }

    static Periodic every_15s(sec_to_us(15), /*start_immediately=*/true);

    // request buck telemetry
    if (every_15s.due()) {
        m_board->requestBuckTelemtry();
    }

    float vin = m_board->getVin();
    float iin = m_board->getIin();
    float pin = m_board->getPin();
    float pout = m_board->getPout();
    float vout = m_board->getVout();
    // ~10 s EWMA at the 2 s poll; reset on big moves (voltage steps) so it never lags a real change
    if (vout > 0.1f && m_voutSmoothed > 0.1f && fabsf(vout - m_voutSmoothed) < 0.012f) {
        m_voutSmoothed += (vout - m_voutSmoothed) * 0.2f;
    } else {
        m_voutSmoothed = vout;
    }
    float iout = m_board->getIout();

    m_vrTemp = m_board->getVRTemp();
    m_vrTempInt = m_board->getVRTempInt();

    ESP_LOGI(TAG, "vin: %.2f, iin: %.2f, pin: %.2f, vout: %.2f, iout: %.2f, pout: %.2f, vr-temp: %.2f, vr-temp-int: %.2f", vin, iin,
             pin, vout, iout, pout, m_vrTemp, m_vrTempInt);


    // currently only implemented for boards with TPS536x7
    uint32_t status = 0;
    Board::Error error = m_board->getFault(&status);
    if (error != Board::Error::NONE) {
        SYSTEM_MODULE.setBoardError(error, status);
        m_board->setVoltage(0.0);
    }

    m_voltage = vin * 1000.0;
    m_current = iin * 1000.0;
    m_power = pin;
}

void PowerManagementTask::applyAsicSettings()
{
    // not available when asics are shutdown
    if (m_shutdown) {
        return;
    }

    // don't change frequency or voltage if
    // asics haven't been initialized
    if (!m_board->isInitialized()) {
        return;
    }

    // the auto-tuner owns clocks and core voltage while it is enabled
    if (!AUTO_TUNER.ownsClocks()) {
        // check if asic voltage changed
        checkCoreVoltageChanged();

        // check if asic frequency changed
        checkAsicFrequencyChanged();
    }

    // check if version rolling frequency changed
    checkVrFrequencyChanged();
}

void PowerManagementTask::requestChipTemps()
{
    // temperature measurements don't work before ASICs
    // are initialized
    if (!m_board->isInitialized()) {
        return;
    }

    m_board->requestChipTemps();
}

void PowerManagementTask::task()
{
    m_board = SYSTEM_MODULE.getBoard();

    // use manual invert polarity setting
    bool invert = m_board->isInvertFanPolarityEnabled();

    m_board->setFanPolarity(invert);

    m_fanController.init(m_board, POLL_RATE);

    vTaskDelay(pdMS_TO_TICKS(1000));
    startTimer();

    uint64_t last_time = esp_timer_get_time();
    while (1) {
        pthread_mutex_lock(&m_loop_mutex);
        pthread_cond_wait(&m_loop_cond, &m_loop_mutex); // Wait for the timer
        pthread_mutex_unlock(&m_loop_mutex);

        uint64_t start = esp_timer_get_time();
        lock();

        applyAsicSettings();

        // request chip temps
        requestChipTemps();

        logChipTemps();

        readAndPublishPowerTelemetry();

        // collect temperatures
        // get the max of all asic measuring temp sensors
        float tmp1075Max = 0.0f;
        for (int i = 0; i < m_board->getNumTempSensors(); i++) {
            float tmp = m_board->getTemperature(i);
            if (tmp) {
                ESP_LOGI(TAG, "Temperature %d: %.2f C", i, tmp);
            }
            tmp1075Max = std::max(tmp1075Max, tmp);
        }

        // get max temp of all chips
        // returns 0 if not available on the hardware
        float intChipTempMax = m_board->getMaxChipTemp();

#ifdef NERDQAXEPLUS
        // NQ+ needs special care - the reading of chip internal temp sensors is way
        // too slow for the PID, so we need to stay compatible.
        // we use the max temp of board temp sensors and ASICs
        // note: m_chipTempMax is not mutexed, single assignment required
        m_chipTempMax = std::max(tmp1075Max, intChipTempMax);
#else
        // on other devices that have the TMUX like the QX we only use
        // the chip temps for the PID
        // note: m_chipTempMax is not mutexed, single assignment required
        m_chipTempMax = intChipTempMax ? intChipTempMax : tmp1075Max;
#endif


        // Run fan controller (reads RPM, drives fans, updates overheat flags)
        m_fanController.update(m_chipTempMax, m_vrTemp);

        // auto-tuner: fresh temperatures, power and fan duty are in now
        if (!m_shutdown && m_board->isInitialized()) {
            AUTO_TUNER.tick();
        }

        // Shutdown if any fan channel reports overheat
        if (m_fanController.isOverheated(0) || m_fanController.isOverheated(1)) {
            uint32_t status = ((uint32_t) m_chipTempMax << 24) | ((uint32_t) m_fanController.getOverheatTemp(0) << 16) |
                              ((uint32_t) m_vrTemp << 8) | ((uint32_t) m_fanController.getOverheatTemp(1));

            // over temperature — ASIC takes priority over VReg-only
            Board::Error overheatErr = Board::Error::VREG_TEMP_FAULT;
            if (m_fanController.isOverheated(0)) overheatErr = Board::Error::TEMP_FAULT;
            SYSTEM_MODULE.setBoardError(overheatErr, status);

            // disables the buck
            m_board->setVoltage(0.0);
            ESP_LOGE(TAG, "System overheated (chip=%.1f°C/thresh=%d°C vr=%.2f°C/thresh=%d°C) - Shutting down asic voltage",
                     m_chipTempMax, m_fanController.getOverheatTemp(0), m_vrTemp, m_fanController.getOverheatTemp(1));
        }
        unlock();
#ifdef MEASURE_LOOP_TIME
        // checks if loop takes too much time
        uint64_t end = esp_timer_get_time();
        uint64_t duration = (end - start) / 1000llu;
        uint64_t interval = (start - last_time) / 1000llu;
        if (duration > POLL_RATE) {
            ESP_LOGE(TAG, "loop taking more then %dms (%llums, interval: %llu)", POLL_RATE, duration, interval);
        }
        last_time = start;
#endif
    }
}
