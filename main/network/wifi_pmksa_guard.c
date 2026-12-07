// Work-around for an ESP-IDF 5.3.4 Wi-Fi crash at boot
// (https://github.com/espressif/esp-idf/issues/17674):
//
//   Guru Meditation Error: Core 0 panic'ed (LoadProhibited)
//   pmksa_cache_flush (pmksa_cache.c:254) <- wpa_sm_pmksa_cache_flush <- wpa_config_reload
//   <- wifi_set_config_process <- ppTask
//
// esp_wifi_set_config(WIFI_IF_STA) before esp_wifi_start() can make the Wi-Fi library flush
// the station's PMKSA cache before the supplicant has created it (the cache is made when the
// station starts), so pmksa_cache_flush() reads through a NULL pointer. Whether it happens
// depends on the stored and the new credentials, so a device can boot fine for months and
// then crash-loop after an update.
//
// The calls into pmksa_cache_flush() from the supplicant are routed here by the linker
// (-Wl,--wrap=pmksa_cache_flush, main/CMakeLists.txt); a cache that doesn't exist yet has
// nothing to flush.

#include <stddef.h>
#include <stdint.h>

struct rsn_pmksa_cache;

void __real_pmksa_cache_flush(struct rsn_pmksa_cache *pmksa, void *network_ctx, const uint8_t *pmk, size_t pmk_len);
void __wrap_pmksa_cache_flush(struct rsn_pmksa_cache *pmksa, void *network_ctx, const uint8_t *pmk, size_t pmk_len);

void __wrap_pmksa_cache_flush(struct rsn_pmksa_cache *pmksa, void *network_ctx, const uint8_t *pmk, size_t pmk_len)
{
    if (pmksa == NULL) {
        return;
    }
    __real_pmksa_cache_flush(pmksa, network_ctx, pmk, pmk_len);
}
