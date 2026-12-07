#pragma once

#include "lvgl.h"
#include "../boards/board.h"
#include "console_ui.h"

LV_IMG_DECLARE(ui_img_safe_png);
LV_IMG_DECLARE(ui_img_found_block_png);

#define TDISPLAYS3_LVGL_TICK_PERIOD_MS 30

class DisplayDriver;

// Owns the LCD screens. The console pages (dashboard, ASICs, pool, power, bitcoin), splash and
// setup screens come from ConsoleUi; this class adds the log, power-off and overlay screens.
class UI {
  protected:
    ConsoleUi m_console;

    // aliases into m_console, kept for the display state machine
    lv_obj_t *ui_Splash1 = nullptr;
    lv_obj_t *ui_Splash2 = nullptr;
    lv_obj_t *ui_PortalScreen = nullptr;
    lv_obj_t *ui_MiningScreen = nullptr; // dashboard page

    lv_obj_t *ui_LogScreen = nullptr;
    lv_obj_t *ui_LogLabel = nullptr;
    lv_obj_t *ui_errOverlayContainer = nullptr;
    lv_obj_t *ui_imageOverlayContainer = nullptr;
    lv_obj_t *ui_PowerOffScreen = nullptr;

    Board *m_board = nullptr;
    DisplayDriver *m_display = nullptr;

    void showImageOverlay(const lv_img_dsc_t *img);
    void hideImageOverlay();

  public:
    UI() {}

    void init(Board *board, DisplayDriver *display);

    lv_obj_t *page(int idx) { return (idx >= 0 && idx < ConsoleUi::PAGE_COUNT) ? m_console.page[idx] : nullptr; }

    void logScreenInit(void);
    void powerOffScreenInit(void);

    void showErrorOverlay(const char *error_message, uint32_t error_code);
    void hideErrorOverlay();

    friend class DisplayDriver;
};
