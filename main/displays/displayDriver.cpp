#include <inttypes.h>
#include <stdio.h>

#include "lv_conf.h"

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "ui.h"
#include "ui_ipc.h"
#include "ui_helpers.h"
#include "global_state.h"
#include "system.h"
#include "macros.h"
#include "button.h"

#include "nvs_config.h"
#include "displayDriver.h"
#include "console_ui.h"
#include "history.h"
#include "share_metrics.h"
#include "tuner/auto_tuner.h"
#include "stratum/stratum_manager_fallback.h"
#include "stratum/stratum_manager_dual_pool.h"

#include <math.h>
#include <string.h>

using namespace console;

#pragma GCC diagnostic ignored "-Wmissing-field-initializers"

static const char *TAG = "TDisplayS3";

#ifdef NERDQX
#define SPLASH1_TIMEOUT_MS 3000
#define SPLASH2_TIMEOUT_MS 5000
#elif defined(Q1370) || defined(Q1373)
#define SPLASH1_TIMEOUT_MS 3000
#define SPLASH2_TIMEOUT_MS 5000
#else
#define SPLASH1_TIMEOUT_MS 3000
#define SPLASH2_TIMEOUT_MS 3000
#endif

// small helpers
static inline int64_t now_us() { return esp_timer_get_time(); }
static inline int32_t elapsed_ms(int64_t start_us, int64_t now) {
    return static_cast<int32_t>((now - start_us) / 1000);
}

DisplayDriver::DisplayDriver() {
    m_animationsEnabled = false;
    m_lastKeypressTime = 0;
    m_displayIsOn = false;
    m_countdownActive = false;
    m_countdownStartTime = 0;
    m_isActiveOverlay = false;
    m_lvglMutex = PTHREAD_MUTEX_INITIALIZER;
    m_isAutoScreenOffEnabled = false;
    m_tempControlMode = 0;
    m_fanSpeed = 0;
    m_shutdownCountdownActive = false;
    m_shutdownStartTime = 0;
    m_shutdownLabel = nullptr;
    m_buttonIgnoreUntil_us = 0;
}

void DisplayDriver::loadSettings() {
    PThreadGuard lock(m_lvglMutex);
    m_isAutoScreenOffEnabled = Config::isAutoScreenOffEnabled();
    m_tempControlMode = SYSTEM_MODULE.getBoard()->getFanMode(0);
    m_fanSpeed = Config::getFanSpeed();
    m_showFoundBlockEnabled = Config::isShowBlockFoundEnabled();

    // shown on the pool page; settings changes call loadSettings() again
    char *host = Config::getHostname();
    snprintf(m_hostname, sizeof(m_hostname), "%s", host ? host : "");
    free(host);
    char *users[2] = {Config::getStratumUser(), Config::getStratumFallbackUser()};
    for (int i = 0; i < 2; i++) {
        // "bc1q....worker" -> "worker" (the address does not fit the screen)
        const char *u = users[i] ? users[i] : "";
        const char *dot = strrchr(u, '.');
        snprintf(m_worker[i], sizeof(m_worker[i]), "%s", (dot && dot[1]) ? dot + 1 : u);
        free(users[i]);
    }
    // when setting was changed, turn on the display LED
    if (!m_isAutoScreenOffEnabled) {
        displayTurnOn();
    }
}

bool DisplayDriver::notifyLvglFlushReady(esp_lcd_panel_io_handle_t panelIo, esp_lcd_panel_io_event_data_t* edata,
                                   void* userCtx) {
    lv_disp_drv_t* dispDriver = (lv_disp_drv_t*)userCtx;
    lv_disp_flush_ready(dispDriver);
    return false;
}

void DisplayDriver::lvglFlushCallback(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* colorMap) {
    esp_lcd_panel_handle_t panelHandle = (esp_lcd_panel_handle_t)drv->user_data;
    int offsetx1 = area->x1;
    int offsetx2 = area->x2;
    int offsety1 = area->y1;
    int offsety2 = area->y2;
    // Copy buffer content to the display
    esp_lcd_panel_draw_bitmap(panelHandle, offsetx1, offsety1, offsetx2 + 1, offsety2 + 1, colorMap);
}

/************ DISPLAY TURN ON/OFF FUNCTIONS *************/
bool DisplayDriver::displayTurnOff(void) {
    if (!m_displayIsOn) {
        return false;
    }
    gpio_set_level(TDISPLAYS3_PIN_NUM_BK_LIGHT, TDISPLAYS3_LCD_BK_LIGHT_OFF_LEVEL);
    gpio_set_level(TDISPLAYS3_PIN_PWR, false);
    ESP_LOGI(TAG, "Screen off");
    m_displayIsOn = false;
    return true;
}

bool DisplayDriver::displayTurnOn(void) {
    if (m_displayIsOn) {
        return false;
    }
    gpio_set_level(TDISPLAYS3_PIN_PWR, true);
    gpio_set_level(TDISPLAYS3_PIN_NUM_BK_LIGHT, TDISPLAYS3_LCD_BK_LIGHT_ON_LEVEL);
    ESP_LOGI(TAG, "Screen on");
    m_displayIsOn = true;
    return true;
}

/************ AUTO TURN OFF DISPLAY FUNCTIONS *************/
void DisplayDriver::startCountdown(void) {
    m_countdownActive = true;
    m_countdownStartTime = esp_timer_get_time();

    if (m_countdownLabel == NULL) {
        lv_obj_t* box = ConsoleUi::panel(lv_scr_act(), 200, 56, C_LINE);
        lv_obj_align(box, LV_ALIGN_CENTER, 0, 8);

        m_countdownLabel = lv_label_create(box);
        lv_label_set_text(m_countdownLabel, "Turning screen off...");
        lv_obj_set_style_text_color(m_countdownLabel, col(C_FG), LV_PART_MAIN);
        lv_obj_set_style_text_font(m_countdownLabel, &ui_font_chakra_md15, LV_PART_MAIN);
        lv_obj_center(m_countdownLabel);
    }
}

void DisplayDriver::displayHideCountdown(void) {
    if (m_countdownLabel) {
        lv_obj_del(lv_obj_get_parent(m_countdownLabel));
        m_countdownLabel = NULL;
    }
}

void DisplayDriver::checkAutoTurnOffScreen(void) {
    if (!m_displayIsOn)
        return;

    int64_t currentTime = esp_timer_get_time();

    if ((currentTime - m_lastKeypressTime) > 30000000) {  // 30 seconds timeout
        if (!m_countdownActive) {
            startCountdown();
        }

        int64_t elapsedTime = (currentTime - m_countdownStartTime) / 1000000;  // Convert to seconds

        if (elapsedTime > 5) {
            displayHideCountdown();
            displayTurnOff();
            m_countdownActive = false;
        }

    } else {
        if (m_countdownActive) {
            displayHideCountdown();
            m_countdownActive = false;
        }
    }
}

void DisplayDriver::startShutdownCountdown() {
    if (m_shutdownCountdownActive) return;

    m_shutdownCountdownActive = true;
    m_isActiveOverlay = true;
    m_shutdownStartTime = esp_timer_get_time();

    lv_obj_t* box = ConsoleUi::panel(lv_scr_act(), 200, 56, C_CRIT);
    lv_obj_align(box, LV_ALIGN_CENTER, 0, 8);

    m_shutdownLabel = lv_label_create(box);
    lv_label_set_text(m_shutdownLabel, "Shutdown in 5");
    lv_obj_set_style_text_color(m_shutdownLabel, col(C_CRIT), LV_PART_MAIN);
    lv_obj_set_style_text_font(m_shutdownLabel, &ui_font_chakra_md15, LV_PART_MAIN);
    lv_obj_center(m_shutdownLabel);
}

void DisplayDriver::updateShutdownCountdown() {
    if (!m_shutdownCountdownActive) return;

    int elapsed = (esp_timer_get_time() - m_shutdownStartTime) / 1000000;
    int remaining = 5 - elapsed;
    if (remaining < 0) remaining = 0;

    if (m_shutdownLabel) {
        char buf[32];
        snprintf(buf, sizeof(buf), "Shutdown in %d", remaining);
        lv_label_set_text(m_shutdownLabel, buf);
    }

    // After 5s → trigger shutdown
    if (elapsed >= 5) {
        hideShutdownCountdown();
        enterState(UiState::PowerOff, esp_timer_get_time());
    }
}

void DisplayDriver::hideShutdownCountdown() {
    if (m_shutdownLabel) {
        lv_obj_del(lv_obj_get_parent(m_shutdownLabel));
        m_shutdownLabel = nullptr;
    }
    m_shutdownCountdownActive = false;
    m_isActiveOverlay = false;
}


void DisplayDriver::increaseLvglTick() {
    lv_tick_inc(TDISPLAYS3_LVGL_TICK_PERIOD_MS);
}

// Refresh screen values
void DisplayDriver::refreshScreen(void) {
    // NOP
}

void DisplayDriver::showError(const char *error_message, uint32_t error_code) {
    PThreadGuard lock(m_lvglMutex);
    // hide the overlay and free the memory in case it was open
    m_ui->hideErrorOverlay();

    // now show the (new) error overlay
    m_ui->showErrorOverlay(error_message, error_code);
    m_isActiveOverlay = true;
    refreshScreen();
}

void DisplayDriver::hideError() {
    PThreadGuard lock(m_lvglMutex);
    // hide the overlay and free the memory
    m_ui->hideErrorOverlay();
    m_isActiveOverlay = false;
}

void DisplayDriver::showFoundBlockOverlay() {
    PThreadGuard lock(m_lvglMutex);
    // hide the overlay and free the memory in case it was open
    m_ui->hideImageOverlay();

    // not enabled?
    if (!m_showFoundBlockEnabled) {
        return;
    }

    // now show the (new) image overlay
    m_ui->showImageOverlay(&ui_img_found_block_png);
    m_foundBlockOverlay = true;
    refreshScreen();
}

void DisplayDriver::hideFoundBlockOverlay() {
    // called from the LVGL task (button press) while the system task may show a new
    // one for another block
    PThreadGuard lock(m_lvglMutex);
    // hide the overlay and free the memory
    m_ui->hideImageOverlay();
    m_foundBlockOverlay = false;
}

void DisplayDriver::lvglTimerTaskWrapper(void *param) {
    DisplayDriver *display = (DisplayDriver*) param;
    display->lvglTimerTask(NULL);
}

void DisplayDriver::safe_screen_change(lv_obj_t * new_scr, lv_scr_load_anim_t anim_type, uint32_t speed, uint32_t delay)
{
    m_screenAnimationRunning = true;
    _ui_screen_change(new_scr, anim_type, speed, delay);

}

bool DisplayDriver::enterState(UiState s, int64_t now)
{
    // we already are in this state
    if (m_state == s) {
        return true;
    }
    UiState previousState = m_state;

    m_state = s;
    m_stateStart_us = now;

    switch (m_state) {
    case UiState::NOP:
        // NOP
        break;
    case UiState::Splash1:
        ESP_LOGI(TAG, "enter state splash1");
        enableLvglAnimations(true);
        break;

    case UiState::Splash2:
        ESP_LOGI(TAG, "enter state splash2");
        enableLvglAnimations(true);
        safe_screen_change(m_ui->ui_Splash2, LV_SCR_LOAD_ANIM_FADE_ON, 500, 0);
        break;

    case UiState::Wait:
        ESP_LOGI(TAG, "enter state wait");
        // Keep Splash2 visible — system task decides next screen (Portal or Mining).
        // Cleaning Splash2 here would leave an empty (white) screen with no replacement.
        break;

    case UiState::Portal:
        ESP_LOGI(TAG, "enter state portal");
        enableLvglAnimations(true);
        safe_screen_change(m_ui->ui_PortalScreen, LV_SCR_LOAD_ANIM_FADE_ON, 500, 0);
        break;

    case UiState::Mining:
    case UiState::Asics:
    case UiState::Pool:
    case UiState::Power:
    case UiState::Chain: {
        const int idx = (int) m_state - (int) UiState::Mining;
        ESP_LOGI(TAG, "enter page %d", idx);
        enableLvglAnimations(true);
        // page to page slides; arriving from splash, setup or identify fades
        const bool fromPage = previousState >= UiState::Mining && previousState <= UiState::Chain;
        safe_screen_change(m_ui->page(idx), fromPage ? LV_SCR_LOAD_ANIM_MOVE_LEFT : LV_SCR_LOAD_ANIM_FADE_ON,
                           fromPage ? 350 : 500, 0);
        break;
    }
    case UiState::Identify:
        ESP_LOGI(TAG, "enter state identify (blink %lums)", m_identifyDuration_ms);
        break;
    case UiState::PowerOff:
        if (!m_ui->ui_PowerOffScreen) {
            m_ui->powerOffScreenInit();
        }
        enableLvglAnimations(false);
        safe_screen_change(m_ui->ui_PowerOffScreen, LV_SCR_LOAD_ANIM_NONE, 0, 0);
        POWER_MANAGEMENT_MODULE.shutdown();
        break;
    }
    return true;
}


void DisplayDriver::updateState(int64_t now, bool btn1Press, bool btn2Press, bool btnBothLongPress)
{
    const int ms = elapsed_ms(m_stateStart_us, now);

    if (btnBothLongPress) {
        enterState(UiState::PowerOff, now);
        return;
    }

    switch (m_state) {
    case UiState::NOP:
        // NOP
        break;
    case UiState::Splash1:
        if (ms >= SPLASH1_TIMEOUT_MS) {
            enterState(UiState::Splash2, now);
        }
        break;

    case UiState::Splash2:
        if (ms >= SPLASH2_TIMEOUT_MS) {
            enterState(UiState::Wait, now);
        }
        break;

    case UiState::Wait:
        // NOP
        break;

    case UiState::Portal:
        enterState(UiState::Portal, now);
        break;

    case UiState::Mining:
    case UiState::Asics:
    case UiState::Pool:
    case UiState::Power:
    case UiState::Chain:
        // button 2 toggles the backlight; button 1 wakes it, then steps through the pages
        if (ledControl(btn1Press, btn2Press)) {
            break;
        }
        if (btn1Press) {
            APIs_FETCHER.enableFetching();
            const int next = ((int) m_state - (int) UiState::Mining + 1) % ConsoleUi::PAGE_COUNT;
            enterState((UiState) ((int) UiState::Mining + next), now);
        }
        break;
    case UiState::Identify:
        if (btn1Press || btn2Press || (uint32_t) ms >= m_identifyDuration_ms) {
            m_isActiveOverlay = false;
            displayTurnOn();
            enterState(UiState::Mining, now);
        } else {
            // blink: 500ms on, 500ms off
            if ((ms / 500) % 2 == 0) {
                displayTurnOn();
            } else {
                displayTurnOff();
            }
        }
        break;
    case UiState::PowerOff:
        // NOP
        break;
    }

}



void DisplayDriver::waitForSplashs() {
    // wait until state is not Splash1 or Splash2
    while ((int) m_state < (int) UiState::Wait) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

bool DisplayDriver::ledControl(bool btn1, bool btn2) {
    // btn1 turns it on
    if (btn1) {
        return displayTurnOn();
    }

    // btn2 toggles the LED
    if (btn2) {
        if (!m_displayIsOn) {
            return displayTurnOn();
        }
        return displayTurnOff();
    }
    return false;
}

uint32_t DisplayDriver::handleLvglTick(int32_t &elapsed_Ani_cycles)
{
    uint32_t wait_ms = 0;

    {
        PThreadGuard lock(m_lvglMutex);
        increaseLvglTick();
        wait_ms = lv_timer_handler();
    }

    if (m_animationsEnabled) {
        const uint32_t fast_cap = 5; // ~200 FPS
        if (++elapsed_Ani_cycles > 80) {
            m_animationsEnabled = false;
            elapsed_Ani_cycles = 0;
        }
        uint32_t sleep_ms = std::min(wait_ms, fast_cap);
        vTaskDelay(pdMS_TO_TICKS(sleep_ms));
        return sleep_ms;
    }

    const uint32_t idle_cap = 50;
    uint32_t sleep_ms = (wait_ms > 0 && wait_ms < idle_cap) ? wait_ms : idle_cap;
    vTaskDelay(pdMS_TO_TICKS(sleep_ms));
    return sleep_ms;
}

void DisplayDriver::processButtons(Button &btn1, Button &btn2, int64_t tnow,
                                   bool &btn1Press, bool &btn2Press, bool &btnBothLongPress)
{
    btn1.update();
    btn2.update();

    uint32_t evt1 = btn1.getEvent();
    uint32_t evt2 = btn2.getEvent();
    bool bothPressed = (evt1 & BTN_EVENT_PRESSED) && (evt2 & BTN_EVENT_PRESSED);
    bool anyPressed = (evt1 & BTN_EVENT_PRESSED) || (evt2 & BTN_EVENT_PRESSED);

    if (anyPressed) {
        m_lastKeypressTime = tnow;
    }

    // Ignore all button events within 200ms of both released
    if (esp_timer_get_time() < m_buttonIgnoreUntil_us) {
        btn1.clearEvent();
        btn2.clearEvent();
        return;
    }

    // Hide found-block overlay if active (own flag: other overlays such as errors
    // come and go independently and must not make it undismissable)
    if ((evt1 & BTN_EVENT_SHORTPRESS || evt2 & BTN_EVENT_SHORTPRESS) && m_foundBlockOverlay) {
        hideFoundBlockOverlay();
        btn1.clearEvent();
        btn2.clearEvent();
        return;
    }

    // --- Shutdown countdown handling ---
    if (bothPressed) {
        if (!m_shutdownCountdownActive) {
            startShutdownCountdown();
        } else {
            updateShutdownCountdown();
        }
        return;
    }

    if (m_shutdownCountdownActive && !bothPressed) {
        hideShutdownCountdown();
        m_buttonIgnoreUntil_us = esp_timer_get_time() + 200 * 1000; // 200ms ignore
        btn1.clearEvent();
        btn2.clearEvent();
        return;
    }

    // Normal button events
    if ((evt1 & BTN_EVENT_LONGPRESS) && (evt2 & BTN_EVENT_LONGPRESS)) {
        btnBothLongPress = true;
        btn1.clearEvent();
        btn2.clearEvent();
    } else {
        if (evt1 & BTN_EVENT_SHORTPRESS) {
            m_lastKeypressTime = tnow;
            btn1Press = true;
            btn1.clearEvent();
        }
        if (evt2 & BTN_EVENT_SHORTPRESS) {
            m_lastKeypressTime = tnow;
            btn2Press = true;
            btn2.clearEvent();
        }
    }
}

void DisplayDriver::handleUiQueueMessages(ui_msg_t &msg, int64_t tnow)
{
    if (xQueueReceive(g_ui_queue, &msg, 0) != pdTRUE) return;

    switch (msg.type) {
        case UI_CMD_HIDE_QR:
            m_isActiveOverlay = false;
            enterState(UiState::Mining, tnow);
            break;
        case UI_CMD_IDENTIFY:
            m_identifyDuration_ms = msg.param;
            m_isActiveOverlay = true;
            enterState(UiState::Identify, tnow);
            break;
    }

    if (msg.payload) {
        free(msg.payload);
        msg.payload = nullptr;
    }
}

void DisplayDriver::handleAutoOffAndOverlays()
{
    if (m_isActiveOverlay || m_foundBlockOverlay) {
        displayTurnOn();
    } else if (m_isAutoScreenOffEnabled) {
        checkAutoTurnOffScreen();
    }
}

void DisplayDriver::lvglTimerTask(void *param)
{
    displayTurnOn();
    m_lastKeypressTime = now_us();
    enterState(UiState::Splash1, now_us());

    int32_t elapsed_Ani_cycles = 0;
    Button btn1(PIN_BUTTON_1, 5000);
    Button btn2(PIN_BUTTON_2, 5000);
    ui_msg_t msg;

    while (true) {
        const int64_t tnow = now_us();
        uint32_t wait_ms = handleLvglTick(elapsed_Ani_cycles);

        if (POWER_MANAGEMENT_MODULE.isShutdown()) {
            // switch into poweroff state
            enterState(UiState::PowerOff, tnow);
            vTaskDelay(pdMS_TO_TICKS(wait_ms));
            continue;
        }

        // --- Handle buttons ---
        bool btn1Press = false, btn2Press = false, btnBothLongPress = false;
        processButtons(btn1, btn2, tnow, btn1Press, btn2Press, btnBothLongPress);

        // animation is running, ignore buttons
        if (m_screenAnimationRunning) {
            btn1Press = false;
            btn2Press = false;
            btnBothLongPress = false;
        }

        // --- Handle queued UI messages ---
        handleUiQueueMessages(msg, tnow);

        // --- Handle auto turn-off and overlays ---
        handleAutoOffAndOverlays();

        // --- Update FSM state ---
        updateState(tnow, btn1Press, btn2Press, btnBothLongPress);
    }
}


// Función para activar las actualizaciones
void DisplayDriver::enableLvglAnimations(bool enable)
{
    m_animationsEnabled = enable;
}

void DisplayDriver::mainCreatSysteTasks(void)
{
    xTaskCreatePinnedToCore(lvglTimerTaskWrapper, "lvgl Timer", 6000, (void*) this, 4, NULL, 1); // Antes 10000
}

lv_obj_t *DisplayDriver::initTDisplayS3(void)
{
    static lv_disp_draw_buf_t disp_buf; // contains internal graphic buffer(s) called draw buffer(s)
    static lv_disp_drv_t disp_drv;      // contains callback functions
    // GPIO configuration
    ESP_LOGI(TAG, "Turn off LCD backlight");
    gpio_config_t bk_gpio_config = {.pin_bit_mask = 1ULL << TDISPLAYS3_PIN_NUM_BK_LIGHT, .mode = GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&bk_gpio_config));

    gpio_pad_select_gpio(TDISPLAYS3_PIN_NUM_BK_LIGHT);
    gpio_pad_select_gpio(TDISPLAYS3_PIN_RD);
    gpio_pad_select_gpio(TDISPLAYS3_PIN_PWR);
    // esp_rom_gpio_pad_select_gpio(TDISPLAYS3_PIN_NUM_BK_LIGHT);
    // esp_rom_gpio_pad_select_gpio(TDISPLAYS3_PIN_RD);
    // esp_rom_gpio_pad_select_gpio(TDISPLAYS3_PIN_PWR);

    gpio_set_direction(TDISPLAYS3_PIN_NUM_BK_LIGHT, GPIO_MODE_OUTPUT);
    gpio_set_direction(TDISPLAYS3_PIN_RD, GPIO_MODE_OUTPUT);
    gpio_set_direction(TDISPLAYS3_PIN_PWR, GPIO_MODE_OUTPUT);

    gpio_set_level(TDISPLAYS3_PIN_RD, true);
    gpio_set_level(TDISPLAYS3_PIN_NUM_BK_LIGHT, TDISPLAYS3_LCD_BK_LIGHT_OFF_LEVEL);

    ESP_LOGI(TAG, "Initialize Intel 8080 bus");
    esp_lcd_i80_bus_handle_t i80_bus = NULL;
    esp_lcd_i80_bus_config_t bus_config = {.dc_gpio_num = TDISPLAYS3_PIN_NUM_DC,
                                           .wr_gpio_num = TDISPLAYS3_PIN_NUM_PCLK,
                                           .clk_src = LCD_CLK_SRC_DEFAULT,
                                           .data_gpio_nums =
                                               {
                                                   TDISPLAYS3_PIN_NUM_DATA0,
                                                   TDISPLAYS3_PIN_NUM_DATA1,
                                                   TDISPLAYS3_PIN_NUM_DATA2,
                                                   TDISPLAYS3_PIN_NUM_DATA3,
                                                   TDISPLAYS3_PIN_NUM_DATA4,
                                                   TDISPLAYS3_PIN_NUM_DATA5,
                                                   TDISPLAYS3_PIN_NUM_DATA6,
                                                   TDISPLAYS3_PIN_NUM_DATA7,
                                               },
                                           .bus_width = 8,
                                           .max_transfer_bytes = LVGL_LCD_BUF_SIZE * sizeof(uint16_t),
                                           .psram_trans_align = LCD_PSRAM_TRANS_ALIGN,
                                           .sram_trans_align = LCD_SRAM_TRANS_ALIGN};
    ESP_ERROR_CHECK(esp_lcd_new_i80_bus(&bus_config, &i80_bus));
    esp_lcd_panel_io_handle_t io_handle = NULL;
    esp_lcd_panel_io_i80_config_t io_config = {
        .cs_gpio_num = TDISPLAYS3_PIN_NUM_CS,
        .pclk_hz = TDISPLAYS3_LCD_PIXEL_CLOCK_HZ,
        .trans_queue_depth = 20,
        .on_color_trans_done = notifyLvglFlushReady,
        .user_ctx = &disp_drv,
        .lcd_cmd_bits = TDISPLAYS3_LCD_CMD_BITS,
        .lcd_param_bits = TDISPLAYS3_LCD_PARAM_BITS,
        .dc_levels =
            {
                .dc_idle_level = 0,
                .dc_cmd_level = 0,
                .dc_dummy_level = 0,
                .dc_data_level = 1,
            }
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i80(i80_bus, &io_config, &io_handle));

    ESP_LOGI(TAG, "Install LCD driver of st7789");
    esp_lcd_panel_handle_t panel_handle = NULL;

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = TDISPLAYS3_PIN_NUM_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };

    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io_handle, &panel_config, &panel_handle));

    esp_lcd_panel_reset(panel_handle);
    esp_lcd_panel_init(panel_handle);
    esp_lcd_panel_invert_color(panel_handle, true);

    esp_lcd_panel_swap_xy(panel_handle, true);

    Board *board = SYSTEM_MODULE.getBoard();
    if (!board->isFlipScreenEnabled()) {
        esp_lcd_panel_mirror(panel_handle, true, false);
    } else {
        esp_lcd_panel_mirror(panel_handle, false, true);
    }

    // the gap is LCD panel specific, even panels with the same driver IC, can have different gap value
    esp_lcd_panel_set_gap(panel_handle, 0, 35);

    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_handle, true));

    ESP_LOGI(TAG, "Turn on LCD backlight");
    gpio_set_level(TDISPLAYS3_PIN_PWR, true);
    gpio_set_level(TDISPLAYS3_PIN_NUM_BK_LIGHT, TDISPLAYS3_LCD_BK_LIGHT_ON_LEVEL);

    ESP_LOGI(TAG, "Initialize LVGL library");
    lv_init();
    // alloc draw buffers used by LVGL
    // it's recommended to choose the size of the draw buffer(s) to be at least 1/10 screen sized
    lv_color_t *buf1 = (lv_color_t*) MALLOC_DMA(LVGL_LCD_BUF_SIZE * sizeof(lv_color_t));
    assert(buf1);
    // initialize LVGL draw buffers
    lv_disp_draw_buf_init(&disp_buf, buf1, NULL, LVGL_LCD_BUF_SIZE);

    ESP_LOGI(TAG, "Register display driver to LVGL");
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = TDISPLAYS3_LCD_H_RES;
    disp_drv.ver_res = TDISPLAYS3_LCD_V_RES;
    disp_drv.flush_cb = lvglFlushCallback;
    disp_drv.draw_buf = &disp_buf;
    disp_drv.user_data = panel_handle;
    lv_disp_t *disp = lv_disp_drv_register(&disp_drv);

    // Configuration is completed.

    ESP_LOGI(TAG, "Install LVGL tick timer");
    // Tick interface for LVGL (using esp_timer to generate 2ms periodic event)
    /*const esp_timer_create_args_t lvgl_tick_timer_args = {
        .callback = &example_increaseLvglTick,
        .name = "lvgl_tick"
    };*/
    esp_timer_handle_t lvgl_tick_timer = NULL;
    // ESP_ERROR_CHECK(esp_timer_create(&lvgl_tick_timer_args, &lvgl_tick_timer));
    // ESP_ERROR_CHECK(esp_timer_start_periodic(lvgl_tick_timer, TDISPLAYS3_LVGL_TICK_PERIOD_MS * 1000));

    ESP_LOGI(TAG, "Display LVGL animation");
    lv_obj_t *scr = lv_disp_get_scr_act(disp);

    return scr;
}

void DisplayDriver::updateCurrentSettings(int pool)
{
    // the console pages show the settings with the live values (updateGlobalState)
    (void) pool;
}

// Everything the console pages show, from the same sources as /api/v2/dashboard.
// Runs on the system task without the LVGL lock.
void DisplayDriver::gatherConsoleData(ConsoleData &d, int pool)
{
    static const ConsoleData s_empty; // reset without a 1.7 kB temporary on the system task's stack
    d = s_empty;
    Board *board = SYSTEM_MODULE.getBoard();
    History *history = SYSTEM_MODULE.getHistory();
    StratumManager *mgr = STRATUM_MANAGER;
    const bool shutdown = POWER_MANAGEMENT_MODULE.isShutdown();

    d.uptimeSec = (uint32_t) ((esp_timer_get_time() - SYSTEM_MODULE.getStartTime()) / 1000000);
    d.shutdown = shutdown;

    // ---- hashrate: 10-minute average once it covers a minute, like the web dashboard ----
    d.hrNow = shutdown ? 0.0f : SYSTEM_MODULE.getCurrentHashrate();
    if (history && !shutdown) {
        double gh10 = 0, gh1 = 0;
        uint32_t cov10 = 0, cov1 = 0;
        bool full10 = false, full1 = false;
        history->getWindow(1, gh10, cov10, full10);
        history->getWindow(0, gh1, cov1, full1);
        if (cov10 >= 60 || full10) {
            d.hr10m = (float) gh10;
            d.hr10mWarming = !full10 && cov10 < 600;
        } else {
            d.hr10m = (float) gh1;
            d.hr10mWarming = true;
        }
    }

    // ---- asics ----
    const int n = board->getAsicCount() < ConsoleData::MAX_ASICS ? board->getAsicCount() : ConsoleData::MAX_ASICS;
    const int cores = board->getAsics() ? board->getAsics()->getSmallCoreCount() : 0;
    AutoTuner::Summary tun = AUTO_TUNER.summary();
    const float base = (tun.enabled && tun.base > 0) ? tun.base : (float) board->getAsicFrequency();
    d.asicCount = n;
    uint64_t totalShares = 0;
    for (int i = 0; i < n; i++) totalShares += history ? history->getAsicShares(i) : 0;
    for (int i = 0; i < n; i++) {
        ConsoleAsic &a = d.asic[i];
        a.freq = board->getChipFrequency(i);
        a.trim = a.freq - base;
        a.ghsExpected = cores > 0 ? a.freq * cores / 1000.0f : 0;
        a.temp = board->getChipTemp(i);
        a.shares = history ? history->getAsicShares(i) : 0;
        if (!shutdown) {
            a.ghs = HASHRATE_MONITOR.getChipHashrate(i);
            const float err = HASHRATE_MONITOR.getChipErrorRate(i);
            a.errPct = (a.ghs + err) > 0 ? err / (a.ghs + err) * 100.0f : 0.0f;
        }
        HashrateMonitor::ChipHealth hl;
        if (HASHRATE_MONITOR.getChipHealth(i, hl)) {
            a.health = hl.level;
            a.vsPeersPct = hl.vsPeersPct;
            a.vsPeersValid = hl.samples >= 12;
            // shares against the split the clocks should give (the web's "vs even")
            const double p = hl.shareExpPct > 0 ? hl.shareExpPct / 100.0 : 1.0 / n;
            if (totalShares >= 20 && p > 0) {
                a.sharesDevPct = (float) (((double) a.shares / ((double) totalShares * p) - 1.0) * 100.0);
                a.sharesZ = hl.sharesZ;
                a.sharesZValid = true;
            }
        }
        d.hrExpected += a.ghsExpected;
        if (a.temp > 0) d.chipTempEstimated = false;
    }

    // ---- tuner / clocks ----
    d.tunerOn = tun.enabled;
    snprintf(d.tunerState, sizeof(d.tunerState), "%s", tun.state ? tun.state : "");
    snprintf(d.tunerBlocker, sizeof(d.tunerBlocker), "%s", tun.blocker ? tun.blocker : "");
    d.baseFreq = base;
    d.coreMv = (tun.enabled && tun.mv > 0) ? tun.mv : board->getAsicVoltageMillis();
    {
        static AutoTuner::LcdStatus ts; // ~400 bytes: keep it off the system task's stack
        ts = AutoTuner::LcdStatus();
        AUTO_TUNER.lcdStatus(ts);
        ConsoleTuner &t = d.tuner;
        t.enabled = ts.enabled;
        t.autoDisabled = ts.autoDisabled;
        t.mode = ts.mode;
        snprintf(t.state, sizeof(t.state), "%s", ts.state ? ts.state : "");
        t.phaseLeftSec = ts.phaseLeftSec;
        t.base = ts.base;
        t.mv = ts.mv;
        t.mvMeasured = ts.mvMeasured;
        t.goodValid = ts.goodValid;
        t.goodBase = ts.goodBase;
        t.goodMv = ts.goodMv;
        snprintf(t.blocker, sizeof(t.blocker), "%s", ts.blocker ? ts.blocker : "");
        t.wFan = ts.wFan;
        t.wPin = ts.wPin;
        t.wTemp = ts.wTemp;
        t.freqMin = ts.freqMin;
        t.freqMax = ts.freqMax;
        t.voltMin = ts.voltMin;
        t.voltMax = ts.voltMax;
        t.tempLimit = ts.tempLimit;
        t.eventCount = ts.eventCount < ConsoleTuner::MAX_EVENTS ? ts.eventCount : ConsoleTuner::MAX_EVENTS;
        for (int k = 0; k < t.eventCount; k++) {
            t.ev[k].agoSec = ts.ev[k].agoSec;
            snprintf(t.ev[k].text, sizeof(t.ev[k].text), "%s", ts.ev[k].text);
        }
        // markers on the power page: where the tuner stops
        d.tunerVrCap = ts.enabled ? (float) ts.vrTempLimit : 0.0f;
        d.tunerChipCap = ts.enabled ? (float) ts.tempLimit : 0.0f;
    }

    // ---- pool ----
    auto fillGbt = [&](ConsoleGbt &g, int pool) {
        StratumTaskGbt::Status s;
        g = ConsoleGbt();
        if (!mgr || !mgr->getGbtStatus(pool, s)) return;
        const int64_t now = esp_timer_get_time();
        g.on = true;
        g.longPoll = s.longPoll;
        g.emptyJob = s.emptyJob;
        g.height = s.height;
        g.txCount = s.txCount;
        g.templateKb = s.templateKb;
        g.fetchMs = s.fetchMs;
        g.fees = s.fees;
        g.reward = s.coinbaseValue;
        g.templateAgeS = s.templateUs ? (int32_t) ((now - s.templateUs) / 1000000) : -1;
        g.nodeAgeS = s.nodeUs ? (int32_t) ((now - s.nodeUs) / 1000000) : -1;
        g.submitted = s.blocksSubmitted;
        g.accepted = s.blocksAccepted;
        strlcpy(g.lastError, s.lastError, sizeof(g.lastError)); // the LCD row cuts it anyway
    };
    if (mgr) {
        d.dualPool = mgr->isDualPool();
        if (mgr->isDualPool()) {
            // dual pool: both pools mine at once, the pool page shows them side by side
            auto *m = static_cast<StratumManagerDualPool *>(mgr);
            for (int p = 0; p < 2; p++) {
                StratumManagerDualPool::PoolSnapshot ps;
                m->getPoolSnapshot(p, ps);
                ConsolePool &q = d.pool[p];
                q.connected = ps.connected;
                snprintf(q.host, sizeof(q.host), "%s", ps.host);
                q.port = ps.port;
                q.split = ps.split;
                q.diff = ps.diff;
                q.accepted = ps.accepted;
                q.rejected = ps.rejected;
                q.pingMs = ps.pingMs;
                q.pingLossPct = ps.pingLossPct;
                q.best = ps.best;
                q.responseMs = SHARE_METRICS.getResponseAvgMs(p);
                fillGbt(q.gbt, p);
                if (mgr->getChainCheck(p).status == StratumManager::CHAIN_MISMATCH) d.chainMismatch = true;
            }
            d.poolIndex = 0;
            snprintf(d.poolHost, sizeof(d.poolHost), "%s", d.pool[0].host);
            d.poolPort = d.pool[0].port;
            d.accepted = mgr->getSharesAccepted();
            d.rejected = mgr->getSharesRejected();
        } else if (mgr->isFallback()) {
            auto *m = static_cast<StratumManagerFallback *>(mgr);
            d.poolIndex = mgr->isUsingFallback() ? 1 : 0;
            m->getCurrentPoolHost(d.poolHost, sizeof(d.poolHost)); // copy: freed when settings reload
            d.poolPort = m->getCurrentPoolPort();
            d.accepted = mgr->getSharesAccepted();
            d.rejected = mgr->getSharesRejected();
            if (mgr->getChainCheck(d.poolIndex).status == StratumManager::CHAIN_MISMATCH) d.chainMismatch = true;
        }
        d.poolConnected = mgr->isAnyConnected();
        d.poolDiff = mgr->getPoolDifficulty();
        d.bestSession = (double) mgr->getBestSessionDiff();
        d.bestAll = (double) mgr->getBestDiff();
        d.blocksSession = mgr->getFoundBlocks();
        d.blocksTotal = mgr->getTotalFoundBlocks();
        d.netDiff = mgr->getNetworkDifficulty();
        fillGbt(d.gbt, d.poolIndex);
    }
    snprintf(d.worker, sizeof(d.worker), "%s", m_worker[d.poolIndex & 1]);
    d.responseMs = SHARE_METRICS.getResponseAvgMs(d.poolIndex);
    {
        // same pool as the web dashboard's ping row (the active one)
        d.pingMs = (float) get_last_ping_rtt();
        const float loss = (float) get_recent_ping_loss();
        d.pingLossPct = loss <= 1.0f ? loss * 100.0f : loss;
    }
    const int64_t lastAcc = SHARE_METRICS.getLastAcceptUs();
    d.lastShareAgeSec = lastAcc ? (int32_t) ((esp_timer_get_time() - lastAcc) / 1000000) : -1;

    // ---- power & cooling ----
    d.pin = POWER_MANAGEMENT_MODULE.getPower();
    d.pinMax = board->getMaxPin();
    d.vin = POWER_MANAGEMENT_MODULE.getVoltage() / 1000.0f;
    d.vinMin = board->getMinVin();
    d.vinMax = board->getMaxVin();
    d.iin = POWER_MANAGEMENT_MODULE.getCurrent() / 1000.0f;
    d.iinMax = board->getMaxCurrentA();
    const float vs = POWER_MANAGEMENT_MODULE.getVoutSmoothed();
    d.vcoreMv = (vs > 0.1f ? vs : board->getVout()) * 1000.0f;
    d.vcoreSetMv = (float) d.coreMv;
    d.vcoreMaxMv = (float) board->getAbsMaxAsicVoltageMillis();
    d.chipTemp = POWER_MANAGEMENT_MODULE.getChipTempMax();
    d.chipLimit = (float) Config::getOverheatTemp();
    d.vrTemp = POWER_MANAGEMENT_MODULE.getVRTemp();
    d.vrTempInt = POWER_MANAGEMENT_MODULE.getVRTempInt();
    {
        const uint16_t vrOff = POWER_MANAGEMENT_MODULE.getFanController().getOverheatTemp(1);
        d.vrLimit = vrOff > 0 ? (float) vrOff : 70.0f;
    }
    d.numFans = board->getNumFans() < 2 ? board->getNumFans() : 2;
    for (int f = 0; f < d.numFans; f++) {
        d.fanRpm[f] = POWER_MANAGEMENT_MODULE.getFanRPM(f);
        d.fanPct[f] = POWER_MANAGEMENT_MODULE.getFanPerc(f);
    }

    // ---- network ----
    {
        PThreadGuard lock(m_lvglMutex); // m_ipText is written by updateIpAddress()
        snprintf(d.ip, sizeof(d.ip), "%s", m_ipText);
        d.eth = m_eth;
        d.can = m_can;
    }
    d.rssi = SYSTEM_MODULE.get_wifi_rssi();
    snprintf(d.hostname, sizeof(d.hostname), "%s", m_hostname);

    // ---- bitcoin network ----
    d.price = APIs_FETCHER.getPrice();
    d.blockHeight = APIs_FETCHER.getBlockHeight();
    d.blocksToHalving = APIs_FETCHER.getBlocksToHalving();
    d.netHashHs = APIs_FETCHER.getNetHashHs();
    if (d.netDiff <= 0) d.netDiff = APIs_FETCHER.getNetDifficultyRaw();
    d.feeFast = APIs_FETCHER.getFastestFee();
    d.feeMid = APIs_FETCHER.getMidFee();
    d.feeLow = APIs_FETCHER.getLowestFee();
    (void) pool;
}

void DisplayDriver::updateGlobalState(int pool)
{
    if (!m_ui) return;
    gatherConsoleData(m_data, pool);
    PThreadGuard lock(m_lvglMutex);
    m_ui->m_console.update(m_data);
}

void DisplayDriver::updateIpAddress(const char *ip_address_str)
{
    PThreadGuard lock(m_lvglMutex);
    snprintf(m_ipText, sizeof(m_ipText), "%s", ip_address_str ? ip_address_str : "");
}

void DisplayDriver::setNetworkIcon(bool eth_connected)
{
    PThreadGuard lock(m_lvglMutex);
    m_eth = eth_connected;
    m_can = false;
}

void DisplayDriver::setCanIcon()
{
    PThreadGuard lock(m_lvglMutex);
    m_can = true;
}

void DisplayDriver::logMessage(const char *message)
{
    PThreadGuard lock(m_lvglMutex);
    if (m_ui->ui_LogScreen == NULL)
        m_ui->logScreenInit();
    lv_label_set_text(m_ui->ui_LogLabel, message);
    enableLvglAnimations(true);
    _ui_screen_change(m_ui->ui_LogScreen, LV_SCR_LOAD_ANIM_NONE, 500, 0);
}

void DisplayDriver::miningScreen(void)
{
    PThreadGuard lock(m_lvglMutex);
    enterState(UiState::Mining, now_us());
}


void DisplayDriver::portalScreen(const char *message)
{
    PThreadGuard lock(m_lvglMutex);
    strlcpy(m_portalWifiName, message, sizeof(m_portalWifiName));
    m_ui->m_console.setPortal(m_portalWifiName);
    enterState(UiState::Portal, now_us());
}

void DisplayDriver::updateWifiStatus(const char *message)
{
    PThreadGuard lock(m_lvglMutex);
    m_ui->m_console.setConnectStatus(message);
    refreshScreen();
}

void DisplayDriver::buttonsInit(void)
{
    gpio_pad_select_gpio(PIN_BUTTON_1);
    gpio_set_direction(PIN_BUTTON_1, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PIN_BUTTON_1, GPIO_PULLUP_ONLY);

    gpio_pad_select_gpio(PIN_BUTTON_2);
    gpio_set_direction(PIN_BUTTON_2, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PIN_BUTTON_2, GPIO_PULLUP_ONLY);
}

/**
 * @brief Program starts from here
 *
 */
void DisplayDriver::init(Board* board)
{
    ESP_LOGI("INFO", "Setting Up TDisplayS3 Screen");

    // Inicializa el GPIO para el botón
    buttonsInit();

    // init the ipc
    ui_ipc_init();

    lv_obj_t *scr = initTDisplayS3();

    m_ui = new UI();
    m_ui->init(board, this);
    // manual_lvgl_update();

    // startUpdateScreenTask(); //Start screen update task
    mainCreatSysteTasks();
}
/**************************  Useful Electronics  ****************END OF FILE***/
