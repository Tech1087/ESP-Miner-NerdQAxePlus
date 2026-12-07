#pragma once

#include <pthread.h>
#include "boards/board.h"
#include "fan_controller.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"


template <class T>
class LockGuard {
public:
    LockGuard(T& obj) : m_obj(obj) { m_obj.lock(); }
    ~LockGuard() { m_obj.unlock(); }
private:
    T& m_obj;
};

class PowerManagementTask {
  protected:
    pthread_mutex_t m_loop_mutex = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t m_loop_cond = PTHREAD_COND_INITIALIZER;

    SemaphoreHandle_t m_mutex;
    TimerHandle_t m_timer;

    char m_logBuffer[256]{};
    float m_chipTempMax = 0;
    float m_vrTemp = 0;
    float m_vrTempInt = 0;
    float m_voltage = 0;
    float m_power = 0;
    float m_current = 0;
    bool m_shutdown = false;
    uint16_t m_lastCoreVoltage = 0;
    uint16_t m_lastAsicFrequency = 0;
    FanController m_fanController;
    Board* m_board = nullptr;

    void checkCoreVoltageChanged();
    void checkAsicFrequencyChanged();
    void checkVrFrequencyChanged();
    float m_voutSmoothed = 0.0f; // core rail, EWMA over ~10 s (the raw reading moves in 1.95 mV steps)
  public:
    float getVoutSmoothed() { return m_voutSmoothed; }
    // version-rolling frequency for a chip running at clockMhz (Hz)
    uint32_t vrFrequencyFor(float clockMhz);
  private:
    void readAndPublishPowerTelemetry();
    void applyAsicSettings();
    void task();

    bool startTimer();
    void trigger();

    void logChipTemps();
    void requestChipTemps();

  public:
    PowerManagementTask();

    // synchronized rebooting to now mess up i2c comms
    void restart();

    static void taskWrapper(void *pvParameters);
    static void create_job_timer(TimerHandle_t xTimer);

    float getPower()
    {
        return m_power;
    };
    float getVoltage()
    {
        return m_voltage;
    };
    float getCurrent()
    {
        return m_current;
    };
    float getChipTempMax()
    {
        return m_chipTempMax;
    };
    float getVRTemp()
    {
        return m_vrTemp;
    };
    float getVRTempInt()
    {
        return m_vrTempInt;
    }

    uint16_t getFanRPM(int channel);

    // the auto-tuner hands clocks back: record what is running so the manual path doesn't redo it
    void markApplied(uint16_t frequency, uint16_t voltageMillis)
    {
        m_lastAsicFrequency = frequency;
        m_lastCoreVoltage = voltageMillis;
    }

    uint16_t getFanPerc(int ch = 0)
    {
        return m_fanController.getSpeedPerc(ch);
    };

    FanController& getFanController()
    {
        return m_fanController;
    }

    void lock() {
        xSemaphoreTakeRecursive(m_mutex, portMAX_DELAY);
    }

    void unlock() {
        xSemaphoreGiveRecursive(m_mutex);
    }

    void shutdown();

    bool isShutdown() {
        return m_shutdown;
    }
};
