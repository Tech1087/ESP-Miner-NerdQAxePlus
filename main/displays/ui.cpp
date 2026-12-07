#include "global_state.h"
#include "ui_helpers.h"
#include "ui.h"

#include "displayDriver.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "../macros.h"

#pragma GCC diagnostic ignored "-Wdeprecated-enum-enum-conversion"

using namespace console;

static void on_screen_loaded(lv_event_t *e)
{
    DisplayDriver *driver = static_cast<DisplayDriver *>(lv_event_get_user_data(e));
    driver->setScreenAnimationRunning(false);
}

void UI::logScreenInit(void)
{
    ui_LogScreen = lv_obj_create(NULL);
    ConsoleUi::styleScreen(ui_LogScreen);

    ui_LogLabel = lv_label_create(ui_LogScreen);
    lv_label_set_text(ui_LogLabel, "");
    lv_obj_set_style_text_color(ui_LogLabel, col(C_FG), 0);
    lv_obj_set_style_text_font(ui_LogLabel, &ui_font_chakra_md13, 0);
    lv_obj_set_width(ui_LogLabel, 304);
    lv_label_set_long_mode(ui_LogLabel, LV_LABEL_LONG_WRAP);
    lv_obj_align(ui_LogLabel, LV_ALIGN_TOP_LEFT, 8, 4);
}

void UI::powerOffScreenInit(void)
{
    ui_PowerOffScreen = lv_obj_create(NULL);
    ConsoleUi::styleScreen(ui_PowerOffScreen);
    lv_obj_set_style_bg_color(ui_PowerOffScreen, lv_color_black(), 0);

    lv_obj_t *img = lv_img_create(ui_PowerOffScreen);
    lv_img_set_src(img, &ui_img_safe_png);
    lv_obj_align(img, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_event_cb(ui_PowerOffScreen, on_screen_loaded, LV_EVENT_SCREEN_LOADED, m_display);
}

// error overlay: a panel with a red border, like the web console's critical banner
void UI::showErrorOverlay(const char *error_message, uint32_t error_code)
{
    ui_errOverlayContainer = ConsoleUi::panel(lv_scr_act(), 290, 84, C_CRIT);
    lv_obj_align(ui_errOverlayContainer, LV_ALIGN_CENTER, 0, 8);

    lv_obj_t *title = lv_label_create(ui_errOverlayContainer);
    lv_obj_set_style_text_font(title, &ui_font_chakra_sb11, 0);
    lv_obj_set_style_text_color(title, col(C_CRIT), 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);
    lv_label_set_text(title, "BOARD ERROR");
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *msg = lv_label_create(ui_errOverlayContainer);
    lv_obj_set_style_text_font(msg, &ui_font_chakra_sb22, 0);
    lv_obj_set_style_text_color(msg, col(C_FG), 0);
    lv_obj_set_width(msg, 272);
    lv_label_set_long_mode(msg, LV_LABEL_LONG_DOT);
    lv_label_set_text(msg, error_message);
    lv_obj_align(msg, LV_ALIGN_LEFT_MID, 0, 0);

    char code[40];
    snprintf(code, sizeof(code), "code 0x%08lX", (unsigned long) error_code);
    lv_obj_t *cl = lv_label_create(ui_errOverlayContainer);
    lv_obj_set_style_text_font(cl, &ui_font_chakra_md13, 0);
    lv_obj_set_style_text_color(cl, col(C_DIM), 0);
    lv_label_set_text(cl, code);
    lv_obj_align(cl, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

void UI::hideErrorOverlay()
{
    if (ui_errOverlayContainer != NULL) {
        lv_obj_del(ui_errOverlayContainer);
        ui_errOverlayContainer = NULL;
    }
}

void UI::showImageOverlay(const lv_img_dsc_t *image)
{
    ui_imageOverlayContainer = lv_obj_create(lv_scr_act());
    lv_obj_remove_style_all(ui_imageOverlayContainer);
    lv_obj_set_size(ui_imageOverlayContainer, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(ui_imageOverlayContainer, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(ui_imageOverlayContainer, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *img = lv_img_create(ui_imageOverlayContainer);
    lv_img_set_src(img, image);
    lv_obj_align(img, LV_ALIGN_CENTER, 0, 0);
}

void UI::hideImageOverlay()
{
    if (ui_imageOverlayContainer != NULL) {
        lv_obj_del(ui_imageOverlayContainer);
        ui_imageOverlayContainer = NULL;
    }
}

void UI::init(Board *board, DisplayDriver *display)
{
    m_board = board;
    m_display = display;

    lv_disp_t *dispp = lv_disp_get_default();
    lv_theme_t *theme = lv_theme_default_init(dispp, col(C_AMBER), col(C_MINT), true, &ui_font_chakra_md13);
    lv_disp_set_theme(dispp, theme);

    m_console.init(board->getDeviceModel(), board->getAsicModel(), board->getAsicCount(),
                   esp_app_get_description()->version);

    ui_Splash1 = m_console.splash1;
    ui_Splash2 = m_console.splash2;
    ui_PortalScreen = m_console.portal;
    ui_MiningScreen = m_console.page[ConsoleUi::PAGE_DASH];

    // the state machine ignores buttons while a screen change animates
    lv_obj_add_event_cb(ui_Splash2, on_screen_loaded, LV_EVENT_SCREEN_LOADED, m_display);
    lv_obj_add_event_cb(ui_PortalScreen, on_screen_loaded, LV_EVENT_SCREEN_LOADED, m_display);
    for (int i = 0; i < ConsoleUi::PAGE_COUNT; i++) {
        lv_obj_add_event_cb(m_console.page[i], on_screen_loaded, LV_EVENT_SCREEN_LOADED, m_display);
    }

    lv_disp_load_scr(ui_Splash1);
}
