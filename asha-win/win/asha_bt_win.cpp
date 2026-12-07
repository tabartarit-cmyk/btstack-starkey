// Adaptation de asha_bt.cpp (Pico-ASHA-Starkey) pour Windows + cle USB.
//
// Differences avec l'original :
//  - plus de cyw43 / watchdog / bouton BOOTSEL / liaison serie ;
//  - la boucle principale est celle de BTstack (windows-winusb) ;
//  - runtime_settings.init() est appele quand le controleur est pret, car le
//    fichier TLV (appairages) n'existe qu'a ce moment ;
//  - la minuterie audio appelle audio_tick_1ms() (signal de test).
// Le reste (SM, GATT client, gestion des deux appareils) est identique.
#include <cstdio>
#include <cstring>
#include <optional>

#include <btstack.h>
#include <pico/time.h>

extern "C" {
#include "rijndael.h"
}

#include "asha_bt.hpp"
#include "asha_comms.hpp"
#include "asha_uuid.hpp"
#include "gatt_server.hpp"
#include "hearing_aid.hpp"
#include "sync_win.hpp"
#include "win_glue.hpp"

namespace asha
{
/* Connection parameters for ASHA
   Note, connection interval is in units of 1.25ms */
constexpr uint16_t asha_conn_interval = 20 / 1.25f;

constexpr uint16_t asha_conn_latency  = 10;

LEDManager led_mgr = {};

LEDManager::Pattern none_connected = {
    .len = 2,
    .interval_ms = 250,
    .delay_ms = 0,
    .pattern = 0b10
};

LEDManager::Pattern one_connected = {
    .len = 2,
    .interval_ms = 100,
    .delay_ms = 0,
    .pattern = 0b10
};

static btstack_packet_callback_registration_t hci_event_cb_reg;
static btstack_packet_callback_registration_t sm_event_cb_reg;

static gatt_client_notification_t notification_listener = {};

static void hci_event_handler(PACKET_HANDLER_PARAMS);

constexpr btstack_time_t ha_audio_interval_ms = 1;
static int process_delay = 0;
static btstack_timer_source_t audio_timer = {};
static void audio_timer_handler(btstack_timer_source_t * timer);

static btstack_timer_source_t auto_pair_timer = {};
static void auto_pair_timer_handler(btstack_timer_source_t * timer);

static btstack_timer_source_t delay_start_timer = {};
static void delay_start_timer_handler(btstack_timer_source_t * timer);

static void add_bonded_to_fal()
{
    gap_load_resolving_list_from_le_device_db();

    sm_key_t irk;
    bd_addr_t addr = {};
    int type = BD_ADDR_TYPE_UNKNOWN;
    int max_count = le_device_db_max_count();
    for (int i = 0; i < max_count; ++i) {
        le_device_db_info(i, &type, addr, irk);
        if (type != BD_ADDR_TYPE_UNKNOWN) {
            gap_whitelist_add((bd_addr_type_t)type, addr);
        }
    }
}

namespace win
{
bool forget_pairings = false;
bool scan_all = false;
std::optional<int> opt_dig_thr_steps;
std::optional<int> opt_min_vol_steps;

// ---- diagnostic du scan ---------------------------------------------------
static unsigned scan_reports = 0;
static unsigned scan_ha_reports = 0;
static bd_addr_t seen_addrs[128];
static int seen_count = 0;

static bool is_new_addr(const bd_addr_t a)
{
    for (int i = 0; i < seen_count; ++i) {
        if (std::memcmp(seen_addrs[i], a, 6) == 0) return false;
    }
    if (seen_count < 128) {
        std::memcpy(seen_addrs[seen_count++], a, 6);
    }
    return true;
}

static void note_scan_report(const AdvertisingReport& r)
{
    ++scan_reports;
    if (r.is_hearing_aid) ++scan_ha_reports;
    if (scan_all && is_new_addr(r.address)) {
        std::printf("scan: %s type=%u rssi=%d nom=\"%s\"%s\n", bd_addr_to_str(r.address),
                    (unsigned)r.address_type, (int)(int8_t)r.rssi, r.name.c_str(),
                    r.is_hearing_aid ? "  <-- ASHA" : "");
    }
}

// ---- filtrage des appareils appaires, cote hote --------------------------
// Les aides utilisent des adresses privees changeantes (RPA). Le filtre par
// liste blanche du controleur ne les reconnait que si le controleur gere la
// resolution d'adresses (LL Privacy), ce qui n'est pas le cas de la puce
// Realtek une fois son firmware charge. On resout donc l'adresse ici, avec les
// IRK des appareils appaires : ah(IRK, prand) == hash.
static bool rpa_matches_irk(const uint8_t* irk, const uint8_t* addr)
{
    uint8_t plain[16] = {};
    plain[13] = addr[0];
    plain[14] = addr[1];
    plain[15] = addr[2];
    uint32_t rk[RKLENGTH(KEYBITS)];
    const int nrounds = rijndaelSetupEncrypt(rk, irk, KEYBITS);
    uint8_t out[16];
    rijndaelEncrypt(rk, nrounds, plain, out);
    return out[13] == addr[3] && out[14] == addr[4] && out[15] == addr[5];
}

static bool is_bonded_addr(const bd_addr_t addr, bd_addr_type_t type)
{
    const bool is_rpa = (type == BD_ADDR_TYPE_LE_RANDOM) && ((addr[0] & 0xC0) == 0x40);
    const int max_count = le_device_db_max_count();
    for (int i = 0; i < max_count; ++i) {
        int entry_type = BD_ADDR_TYPE_UNKNOWN;
        bd_addr_t entry_addr = {};
        sm_key_t irk = {};
        le_device_db_info(i, &entry_type, entry_addr, irk);
        if (entry_type == BD_ADDR_TYPE_UNKNOWN) continue;
        if ((int)type == entry_type && std::memcmp(entry_addr, addr, 6) == 0) return true;
        if (is_rpa && rpa_matches_irk(irk, addr)) return true;
    }
    return false;
}

static btstack_timer_source_t stats_timer = {};
static void stats_timer_handler(btstack_timer_source_t* timer)
{
    btstack_run_loop_set_timer(timer, 5000);
    btstack_run_loop_add_timer(timer);
    // is_new_addr() ne compte que si --scan-all ; on compte toujours les rapports
    // Ne rien afficher si rien n'a change (apres la connexion des deux aides).
    static unsigned last_reports = ~0u;
    if (scan_reports != last_reports) {
        std::printf("[scan] %u publicites recues, dont %u ASHA\n", scan_reports, scan_ha_reports);
        std::fflush(stdout);
        last_reports = scan_reports;
    }
}

static btstack_timer_source_t shutdown_timer = {};

static void shutdown_timer_handler(btstack_timer_source_t *)
{
    hci_power_control(HCI_POWER_OFF);
}

void request_shutdown()
{
    // ACP Stop puis deconnexion des appareils, puis arret du controleur.
    HearingAid::request_disconnect_all();
    btstack_run_loop_set_timer_handler(&shutdown_timer, &shutdown_timer_handler);
    btstack_run_loop_set_timer(&shutdown_timer, 1500);
    btstack_run_loop_add_timer(&shutdown_timer);
}

void bt_setup()
{
    /* L2CAP init required for basic btstack functionality */
    l2cap_init();

    /* Init the security manager. This takes care of pairing
       with hearing aids, and also allows reconnecting to already
       paired hearing aids */
    sm_init();
    sm_set_secure_connections_only_mode(false);
    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    sm_set_authentication_requirements(HearingAid::auth_req);
    sm_allow_ltk_reconstruction_without_le_device_db_entry(0);

    /* Init GATT client. Required to read/write GATT characteristics */
    gatt_client_init();
    gatt_client_set_required_security_level(LEVEL_0);

    /* Minimal GATT server (GAP, GATT, Device Information). The Starkey aids
       send an ATT request for the PnP ID right after connecting. */
    gatt_server_init();

    /* Setup main packet handlers */
    hci_event_cb_reg.callback = &hci_event_handler;
    hci_add_event_handler(&hci_event_cb_reg);

    sm_event_cb_reg.callback = &HearingAid::handle_sm;
    sm_add_event_handler(&sm_event_cb_reg);

    /* Register notification listener */
    gatt_client_listen_for_characteristic_value_updates(
        &notification_listener,
        &HearingAid::handle_gatt_notification,
        GATT_CLIENT_ANY_CONNECTION,
        NULL
    );

    /* Start BTStack */
    hci_power_control(HCI_POWER_ON);
}
} // namespace win

static void audio_timer_handler(btstack_timer_source_t* timer)
{
    btstack_run_loop_set_timer(timer, ha_audio_interval_ms);
    btstack_run_loop_add_timer(timer);

    // Source audio (signal de test, plus tard la capture Windows)
    win::audio_tick_1ms();

    // First process audio
    if (HearingAid::process_audio()) {
        // if audio is sent to HA, delay other processing
        process_delay = 5;
    }

    if (process_delay > 0) {
        --process_delay;
        return;
    }

    HearingAid::process();
}

static void auto_pair_timer_handler([[maybe_unused]] btstack_timer_source_t * timer)
{
    // Pas d'application de controle : appairage automatique, comme le Pico
    // sans USB serie.
    HearingAid::set_auto_pair_enabled(true);
}

static void delay_start_timer_handler([[maybe_unused]] btstack_timer_source_t *timer)
{
    // Set the audio timer handler
    btstack_run_loop_set_timer_handler(&audio_timer, &audio_timer_handler);
    btstack_run_loop_set_timer(&audio_timer, ha_audio_interval_ms);
    btstack_run_loop_add_timer(&audio_timer);

    // Set the auto pair timer handler
    btstack_run_loop_set_timer_handler(&auto_pair_timer, &auto_pair_timer_handler);
    btstack_run_loop_set_timer(&auto_pair_timer, 10000);
    btstack_run_loop_add_timer(&auto_pair_timer);

    HearingAid::start_scan();

    btstack_run_loop_set_timer_handler(&win::stats_timer, &win::stats_timer_handler);
    btstack_run_loop_set_timer(&win::stats_timer, 5000);
    btstack_run_loop_add_timer(&win::stats_timer);
}

static void hci_event_handler(PACKET_HANDLER_PARAMS)
{
    if (packet_type != HCI_EVENT_PACKET) { return; }

    bd_addr_t local_addr;
    uint8_t hci_ev_type = hci_event_packet_get_type(packet);
    AdvertisingReport report;

    switch(hci_ev_type) {
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) {
                // Le TLV (appairages, reglages) est pret : charger les reglages.
                runtime_settings.init();
                usb_settings = runtime_settings.get_usb_settings();
                if (win::opt_dig_thr_steps || win::opt_min_vol_steps) {
                    USBSettings ns = usb_settings;
                    if (win::opt_dig_thr_steps) ns.dig_thr = (int16_t)(*win::opt_dig_thr_steps * ASHA_USB_VOL_RES);
                    if (win::opt_min_vol_steps) ns.min_vol = (int16_t)(*win::opt_min_vol_steps * ASHA_USB_VOL_RES);
                    if (ns) {
                        runtime_settings.set_usb_settings(ns);   // enregistre dans le .tlv
                        usb_settings = ns;
                    } else {
                        std::printf("Reglages de volume invalides (seuil %d, minimum %d) : ignores.\n",
                                    win::opt_dig_thr_steps.value_or(usb_settings.dig_thr / ASHA_USB_VOL_RES),
                                    win::opt_min_vol_steps.value_or(usb_settings.min_vol / ASHA_USB_VOL_RES));
                    }
                }
                std::printf("Volume : attenuation numerique sous %d, minimum %d (pas ASHA de 0,375 dB).\n",
                            usb_settings.dig_thr / ASHA_USB_VOL_RES, usb_settings.min_vol / ASHA_USB_VOL_RES);

                add_bonded_to_fal();
                // Set connection parameters including connection interval
                // by default. Values taken from Android
                gap_set_connection_parameters(0x0030, 0x0030, asha_conn_interval, asha_conn_interval, asha_conn_latency, 100, 12, 12);
                gap_local_bd_addr(local_addr);
                std::printf("BTstack pret sur %s\n", bd_addr_to_str(local_addr));
                std::fflush(stdout);
                if (win::forget_pairings || !runtime_settings.get_full_set_paired()) {
                    HearingAid::delete_pair();
                }
                btstack_run_loop_set_timer_handler(&delay_start_timer, &delay_start_timer_handler);
                btstack_run_loop_set_timer(&delay_start_timer, 0);
                btstack_run_loop_add_timer(&delay_start_timer);
            }
            break;
        /* Every time a GAP advertising report is received, handle it here */
        case GAP_EVENT_EXTENDED_ADVERTISING_REPORT:
            [[fallthrough]];
        case GAP_EVENT_ADVERTISING_REPORT:
            if (hci_ev_type == GAP_EVENT_EXTENDED_ADVERTISING_REPORT) {
                report = AdvertisingReport(packet, true);
            } else {
                report = AdvertisingReport(packet, false);
            }

            win::note_scan_report(report);
            if (HearingAid::is_addr_connected(report.address)) return;
            // Jeu complet deja appaire : ne se reconnecter qu'aux appareils appaires.
            if (runtime_settings.get_full_set_paired()
                && !win::is_bonded_addr(report.address, report.address_type)) return;
            HearingAid::on_ad_report(report);
            break;
        case HCI_EVENT_META_GAP:
            if (hci_event_gap_meta_get_subevent_code(packet) == GAP_SUBEVENT_LE_CONNECTION_COMPLETE) {
                hci_con_handle_t handle = gap_subevent_le_connection_complete_get_connection_handle(packet);
                bd_addr_t addr = {};
                gap_subevent_le_connection_complete_get_peer_address(packet, addr);
                HearingAid::on_connected(addr, handle);
            }
            break;
        case HCI_EVENT_LE_META:
            if (hci_event_le_meta_get_subevent_code(packet) == HCI_SUBEVENT_LE_DATA_LENGTH_CHANGE) {
                hci_con_handle_t handle = hci_subevent_le_data_length_change_get_connection_handle(packet);
                uint16_t rx_octets = hci_subevent_le_data_length_change_get_max_rx_octets(packet);
                uint16_t rx_time = hci_subevent_le_data_length_change_get_max_rx_time(packet);
                uint16_t tx_octets = hci_subevent_le_data_length_change_get_max_tx_octets(packet);
                uint16_t tx_time = hci_subevent_le_data_length_change_get_max_tx_time(packet);
                HearingAid::on_data_len_set(handle, rx_octets, rx_time, tx_octets, tx_time);
            }
            break;
        case HCI_EVENT_NUMBER_OF_COMPLETED_PACKETS:
        {
            // Retour de tampon d'une liaison : sert a mesurer son rythme (synchronisation G/D)
            const uint64_t t_us = time_us_64();
            // octet 2 : nombre de liaisons ; puis, par liaison, poignee (2) et nombre de paquets (2)
            const int n = size > 2 ? packet[2] : 0;
            for (int i = 0; i < n && size >= 3 + 4 * (i + 1); ++i) {
                win::sync_note_nocp((uint16_t)(little_endian_read_16(packet, 3 + 4 * i) & 0x0fff),
                                    little_endian_read_16(packet, 5 + 4 * i), t_us);
            }
            break;
        }
        case HCI_EVENT_DISCONNECTION_COMPLETE:
        {
            hci_con_handle_t handle = hci_event_disconnection_complete_get_connection_handle(packet);
            uint8_t status = hci_event_disconnection_complete_get_status(packet);
            uint8_t reason = hci_event_disconnection_complete_get_reason(packet);
            HearingAid::on_disconnected(handle, status, reason);
            break;
        }
        default:
            break;
    }
}

AdvertisingReport::AdvertisingReport(uint8_t* packet, bool extended)
{
    uint8_t         length;
    const uint8_t * data;
    if (extended) {
        gap_event_extended_advertising_report_get_address(packet, address);
        event_type = gap_event_extended_advertising_report_get_advertising_event_type(packet);
        address_type = (bd_addr_type_t)gap_event_extended_advertising_report_get_address_type(packet);
        rssi = gap_event_extended_advertising_report_get_rssi(packet);
        length = gap_event_extended_advertising_report_get_data_length(packet);
        data = gap_event_extended_advertising_report_get_data(packet);
    } else {
        gap_event_advertising_report_get_address(packet, address);
        event_type = gap_event_advertising_report_get_advertising_event_type(packet);
        address_type = (bd_addr_type_t)gap_event_advertising_report_get_address_type(packet);
        rssi = gap_event_advertising_report_get_rssi(packet);
        length = gap_event_advertising_report_get_data_length(packet);
        data = gap_event_advertising_report_get_data(packet);
    }
    check_if_ha(length, data);
}

void AdvertisingReport::check_if_ha(uint8_t length, const uint8_t * data)
{
    ad_context_t context;
    for (ad_iterator_init(&context, length, data) ; ad_iterator_has_more(&context) ; ad_iterator_next(&context)) {
        uint8_t data_type    = ad_iterator_get_data_type(&context);
        uint8_t size         = ad_iterator_get_data_len(&context);
        const uint8_t * adv_data = ad_iterator_get_data(&context);
        int i = 0;
        uint8_t tmp_uuid128[16] = {};
        switch(data_type) {
        case BLUETOOTH_DATA_TYPE_INCOMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS:
        case BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS:
            for (i = 0; i < size; i += sizeof(uint16_t)) {
                if (little_endian_read_16(adv_data, i) == AshaUUID::service16) {
                    //LOG_SCAN("ASHA 16 bit service discovered");
                    is_hearing_aid = true;
                }
            }
            break;
        case BLUETOOTH_DATA_TYPE_INCOMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS:
        case BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS:
            for (i = 0; i < size; i += AshaUUID::service.size()) {
                reverse_128(adv_data + i, tmp_uuid128);
                if (AshaUUID::service == tmp_uuid128) {
                    //LOG_SCAN("ASHA 128 bit UUID service discovered");
                    is_hearing_aid = true;
                } else if (MfiUUID::service == tmp_uuid128) {
                    //LOG_SCAN("MFI UUID discovered");
                    is_hearing_aid = true;
                }
            }
            break;
        case BLUETOOTH_DATA_TYPE_SERVICE_DATA_16_BIT_UUID:
            if (size >= 2 && little_endian_read_16(adv_data, 0) == AshaUUID::service16) {
                //LOG_SCAN("ASHA 16 bit service data discovered");
                is_hearing_aid = true;
            }
            break;
        case BLUETOOTH_DATA_TYPE_SHORTENED_LOCAL_NAME:
        case BLUETOOTH_DATA_TYPE_COMPLETE_LOCAL_NAME:
            name.clear();
            name.append((const char*)adv_data, size);
            break;
        default:
            break;
        }
    }
}

} // namespace asha
