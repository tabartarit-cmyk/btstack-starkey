#pragma once

#include <array>
#include <cstdint>
#include <span>

#include <etl/string.h>

#include "asha_audio.h"
#include "asha_bt.hpp"
#include "asha_comms.hpp"

namespace asha
{

constexpr int ha_process_delay_ticks = 500;

// How long the audio loop is allowed to sit in Ready with the host
// actively delivering audio but L2CAP credits stuck below the start
// gate, before recreating the L2CAP CoC to recover. Audio loop ticks
// at 1 ms, so this is 3 seconds.
constexpr uint32_t ready_stuck_timeout_ticks = 3000;

// A queued ASHA SDU must be accepted and handed to the controller promptly.
// The audio loop runs every millisecond; 120 ms is several connection events
// but short enough to recover before a hearing aid's no-audio watchdog fires.
constexpr uint32_t audio_tx_stuck_timeout_ticks = 120;

// A hearing aid can remain in its streaming state even when the encoder has
// stopped producing SDUs. Detect that separately from a pending L2CAP send so
// the stream can be stopped cleanly before the aid's no-audio watchdog drops
// the ACL connection. The audio loop runs every millisecond.
constexpr uint32_t audio_sdu_gap_timeout_ticks = 500;

// If a controlled CoC close does not complete, fall back to reconnecting the
// BLE link rather than leaving the aid without a usable audio transport.
constexpr uint32_t l2cap_close_stuck_timeout_ticks = 1000;

// The ASHA spec has the aid answer an ACP Stop with an AudioStatusPoint (ASP)
// notification. Some aids (seen on Starkey G Series AI) only acknowledge the
// ATT write and never send it, while they do send one for an ACP Start. Waiting
// for the notification forever left the aid in AudioState::Stop for good, so no
// stream could be started again after the PC had paused its sound, and the
// other aid was blocked too through stop_request_from_other. Once the ACP Stop
// write is acknowledged, give the notification this long to arrive and then
// carry on as if it had. A notification normally follows within a few
// milliseconds. The audio loop runs every millisecond.
constexpr uint32_t stop_notify_wait_ticks = 150;

// Upper bound for the whole Stop state, in case even the acknowledgement of the
// ACP Stop write never shows up.
constexpr uint32_t stop_max_ticks = 1000;

// An ACP Start that the aid never answers with its ASP notification would leave
// it in AudioState::Start for good. After this long, reconnect the BLE link,
// which is what Disable/Enable Connections in the control application does by
// hand. The aids normally answer within a few milliseconds.
constexpr uint32_t start_notify_timeout_ticks = 3000;

// Synchronised restart of the two aids. When both aids are connected, an aid
// that is ready to start (AudioState::Ready) waits until the other one is ready
// to start too, so that both ACP Start are sent in the same pass of the audio
// loop, whatever made the stream stop (silence on USB, BOOTSEL click, error...).
// Safety net: after this long (audio loop ticks, 1 ms) the aid starts alone, as
// it did before, so that a stuck aid can never block the other one.
constexpr uint32_t start_sync_timeout_ticks = 1500;

// When both aids are starting together, the ASP "start OK" notification of one
// can reach the Pico much later than the other's (the two BLE links have their
// own connection events, tens of ms apart). The aid answering first then holds
// its audio back for at most this long (ticks, 1 ms) so that both aids begin on
// the same SDU, in stereo, instead of one starting alone in mono and the other
// joining a running stream. Must stay below audio_sdu_gap_timeout_ticks.
constexpr uint32_t peer_start_hold_ticks = 300;

// Automatic resynchronisation of the two aids. While both aids stream, the time
// at which each aid has finished receiving the SDU with the same index is
// compared (the aids play what they receive after a fixed delay, so this offset
// is about the offset heard between the ears). The average over
// sync_window_pairs SDUs (10 ms each) is checked, but only
//  - at the start of a stream (the first sync_start_windows windows): when it
//    stays above PICO_ASHA_SYNC_MAX_OFFSET_US for sync_bad_windows_limit windows
//    in a row, a restart of both aids is requested (same as a BOOTSEL click);
//  - then only during silences of the PCM audio lasting at least
//    sync_silence_min_ms, where sync_silence_bad_windows bad windows (also
//    counted across silences) trigger the restart, which nobody hears.
// Nothing is measured while there is sound, which spares the chip. At most
// sync_max_auto_attempts automatic restarts are made in a row, so that a weak
// radio link cannot cause endless restarts. 0 disables the whole feature.
#ifndef PICO_ASHA_SYNC_MAX_OFFSET_US
#define PICO_ASHA_SYNC_MAX_OFFSET_US 25000
#endif
constexpr uint32_t sync_max_offset_us = PICO_ASHA_SYNC_MAX_OFFSET_US;
constexpr uint32_t sync_window_pairs = 16;
constexpr uint32_t sync_start_windows = 10;
constexpr uint32_t sync_bad_windows_limit = 5;
constexpr uint32_t sync_silence_min_ms = 150;
constexpr uint32_t sync_silence_bad_windows = 2;
constexpr uint32_t sync_max_auto_attempts = 3;

// Bouton BOOTSEL : délai laissé aux aids pour recevoir l'ACP Stop avant de les
// déconnecter. Boucle audio = 1 ms.
constexpr uint32_t stop_before_disconnect_ticks = 500;

enum class Side  {Left = 0, Right = 1};
enum class Mode  {Mono = 0, Binaural = 1};
enum class Codec {G722_16, G722_24};

struct ROP
{
    uint8_t raw_data[17] = {};

    void read(const uint8_t* data) { memcpy(raw_data, data, sizeof(raw_data)); }
    Side side() { return (raw_data[1] & 0b00000001) ? Side::Right : Side::Left; }
    Mode mode() { return (raw_data[1] & 0b00000010) ? Mode::Binaural : Mode::Mono; }
    uint16_t mfg_id() { return little_endian_read_16(raw_data, 2); }
    std::span<uint8_t, 6> unique_id() { return std::span<uint8_t, 6>(raw_data + 4, 6); }
    bool le_coc_supported() { return (raw_data[10] & 0b00000001); }
    uint16_t render_delay() { return little_endian_read_16(raw_data, 11); }
    bool supports_codec(Codec c) {
        uint16_t codecs = little_endian_read_16(raw_data, 15);
        switch (c) {
            case Codec::G722_16:
                return codecs & 0b0000000000000010;
            case Codec::G722_24:
                return codecs & 0b0000000000000100;
        }
    }

    explicit operator bool() const { return raw_data[0]; } 
};

struct HearingAid
{
    enum ProcessState : uint32_t {
        ProcessUnset        = 1U <<  0,
        DiscoverServices    = 1U <<  1,
        PairBond            = 1U <<  2,
        DataLength          = 1U <<  3,
        DiscoverChars       = 1U <<  4,
        ReadChars           = 1U <<  5,
        ConnectL2CAP        = 1U <<  6,
        EnBattNotification  = 1U <<  7,
        EnASPNotification   = 1U <<  8,
        Finalize            = 1U <<  9,
        Audio               = 1U << 10,
        CloseL2CAP          = 1U << 11,
        Disconnect          = 1U << 29,
        Done                = 1U << 30,
        ProcessBusy         = 1U << 31
    };

    enum AudioState : uint32_t {
        AudioUnset          = 1U <<  0,
        Ready               = 1U <<  1,
        Start               = 1U <<  2,
        Streaming           = 1U <<  3,
        Stop                = 1U <<  4,
        AudioBusy           = 1U << 31
    };

    bool connected = false;
    bool cached    = false;

    uint32_t process_state = ProcessState::ProcessUnset;
    uint32_t audio_state   = AudioState::AudioUnset;

    HearingAid* other = nullptr;

    /* BT Remote connection vars */

    bd_addr_t addr = {};
    hci_con_handle_t conn_handle = HCI_CON_HANDLE_INVALID;
    uint16_t cid = 0U;

    /* Common BT vars */

    etl::string<32> device_name = {};
    etl::string<32> manufacturer = {};
    etl::string<32> model = {};
    etl::string<32> fw_vers = {};
    etl::string<32> sw_vers = {};

    /* ASHA vars */

    uint8_t psm = 0U;
    ROP rop = {};

    const char* side_str = "Unknown";

    /* SM vars */

    inline static uint8_t auth_req;
    bool paired_and_bonded = false;

    /* MFI vars */

    uint8_t battery_level = 0;

    /* Member functions */
    
    HearingAid();

    static void process();
    static int num_connected();
    static bool full_set_connected();

    static void on_serial_host_connected();
    static bool is_addr_connected(const bd_addr_t addr);
    static void set_connections_allowed(bool allowed);
    static void set_audio_streaming_enabled(bool enabled);
    static void set_auto_pair_enabled(bool enabled);
    static void start_scan();

    /* Fonctions utilisées par le bouton BOOTSEL */
    static bool get_connections_allowed();
    // Envoie l'ACP Stop aux aids qui diffusent, puis le flux repart tout seul
    // dès que chaque aid a confirmé l'arrêt (aucune attente fixe). Renvoie false
    // si rien n'a été fait (connexions coupées, aucun aid ne diffuse...).
    static bool request_audio_restart();
    static void sync_window_reset();
    void note_tx_done();
    // Envoie l'ACP Stop aux aids puis les déconnecte (connexions désactivées).
    static void request_disconnect_all();
    // Efface les appairages et relance une recherche avec appairage automatique.
    static void start_pairing();
    // Remet la LED dans l'état correspondant à la situation actuelle.
    static void refresh_led();

    static void on_ad_report(const AdvertisingReport& report);
    static void connect(const bd_addr_t addr, bd_addr_type_t addr_type);
    static void on_connected(bd_addr_t addr, hci_con_handle_t handle);
    static void on_disconnected(hci_con_handle_t handle, uint8_t status, uint8_t reason);
    static void on_data_len_set(hci_con_handle_t handle, uint16_t rx_octets, uint16_t rx_time, uint16_t tx_octets, uint16_t tx_time);
    static void delete_pair();
    static void delete_pair(uint16_t conn_id);
    static void handle_sm(PACKET_HANDLER_PARAMS);
    static void handle_service_discovery(PACKET_HANDLER_PARAMS);
    static void handle_char_discovery(PACKET_HANDLER_PARAMS);
    static void handle_char_read(PACKET_HANDLER_PARAMS);
    static void handle_acp_write(PACKET_HANDLER_PARAMS);
    static void handle_l2cap_cbm(PACKET_HANDLER_PARAMS);
    static void handle_notification_reg(PACKET_HANDLER_PARAMS);
    static void handle_gatt_notification(PACKET_HANDLER_PARAMS);
    static bool process_audio();

    // asha-win : poignees de connexion des deux aides quand elles diffusent toutes les deux.
    static bool get_stream_handles(hci_con_handle_t& left, hci_con_handle_t& right);

private:
    /* GATT structures */

    struct {
        struct {
            gatt_client_service_t service = {};
            gatt_client_characteristic_t device_name = {};
        } gap = {};

        struct {
            gatt_client_service_t service = {};
            gatt_client_characteristic_t manufacture_name = {};
            gatt_client_characteristic_t model_num = {};
            gatt_client_characteristic_t fw_vers = {};
            gatt_client_characteristic_t sw_vers = {};
        } dis = {};

        struct {
            gatt_client_service_t service = {};
            gatt_client_characteristic_t rop = {};
            gatt_client_characteristic_t acp = {};
            gatt_client_characteristic_t asp = {};
            gatt_client_characteristic_t vol = {};
            gatt_client_characteristic_t psm = {};  
        } asha = {};

        struct {
            gatt_client_service_t service = {};
            gatt_client_characteristic_t battery = {};
        } mfi = {};
    } services = {};

    std::array<gatt_client_service_t*, 4> service_arr = {
        &services.gap.service,
        &services.dis.service,
        &services.asha.service,
        &services.mfi.service
    };
    std::array<comm::EventType, 4> service_ev_arr = {
        comm::EventType::DiscGAPChar, comm::EventType::DiscDISChar, comm::EventType::DiscASHAChar, comm::EventType::DiscMFIChar,
    };
    size_t service_index = 0;

    std::array<gatt_client_characteristic_t*, 8> chars_arr = {
        &services.asha.rop,
        &services.gap.device_name,
        &services.dis.manufacture_name,
        &services.dis.model_num,
        &services.dis.fw_vers,
        &services.dis.sw_vers,
        &services.asha.psm,
        &services.mfi.battery,
    };
    std::array<comm::EventType, 8> chars_ev_arr = {
        comm::EventType::ROPRead, comm::EventType::DevNameRead, comm::EventType::MfgRead, comm::EventType::ModelRead,
        comm::EventType::FWRead,  comm::EventType::SWRead,      comm::EventType::PSMRead, comm::EventType::MfiBatteryRead,
    };
    size_t chars_index = 0;
    constexpr static size_t cached_chars_index = 6;
    /* L2CAP credit management */

    uint16_t credits = 0;
    uint32_t zero_credits_cooldown = 0;
    uint32_t ready_stuck_ticks = 0;
    int8_t curr_vol = -128;
    // asha-win : une ecriture de volume refusee (ATT/HCI occupe) est reessayee au tick suivant.
    bool volume_resend = false;

    // Array to store current AudioControlPoint command packet
    std::array<uint8_t, 5> acp_cmd_packet = {};

    inline static std::array<HearingAid*, 2> hearing_aids;

    int process_delay_ticks = 0;
    int error_count = 0;

    uint32_t curr_read_index = 0U;
    uint32_t audio_start_index = 0U;
    bool first_audio_send = false;
    // BTstack only retains a pointer to an outgoing SDU. Keep a per-aid copy
    // while the L2CAP send is pending so the encoder ring cannot overwrite it.
    std::array<uint8_t, ASHA_SDU_SIZE_BYTES> audio_tx_buffer = {};
    uint8_t* audio_data = nullptr;
    uint32_t audio_tx_pending_ticks = 0U;
    uint32_t audio_sdu_gap_ticks = 0U;
    uint32_t l2cap_close_ticks = 0U;

    bool stop_request_from_other = false;

    // Audio loop ticks spent in the current ACP Start/Stop transition and
    // whether the ATT write that began it has been acknowledged by the aid.
    uint32_t acp_wait_ticks = 0U;
    bool acp_write_acked = false;

    // Ticks spent in Ready, able to start, while waiting for the other aid
    // (see start_sync_timeout_ticks).
    uint32_t sync_wait_ticks = 0U;

    // Streaming, but holding its audio back until the other aid has answered its
    // own ACP Start (see peer_start_hold_ticks).
    bool sync_hold = false;
    uint32_t sync_hold_ticks = 0U;

    std::array<uint8_t, ASHA_SDU_SIZE_BYTES> recv_buff = {};

    uint16_t conn_id = comm::unset_conn_id;

    inline static uint16_t next_conn_id;

    inline static bool connections_allowed;
    inline static bool audio_streaming_enabled;
    inline static bool auto_pair_enabled;

    // Compteurs (en ticks de la boucle audio) des actions différées du bouton
    inline static bool audio_restart_requested = false;

    // Measure of the offset between the aids (see sync_max_offset_us)
    inline static uint64_t sync_sum_us = 0U;
    inline static uint32_t sync_pairs = 0U;
    inline static uint32_t sync_bad_windows = 0U;
    inline static uint32_t sync_start_windows_left = 0U;
    inline static uint32_t sync_attempts = 0U;
    inline static bool sync_reported = false;
    std::array<uint32_t, 8> tx_done_idx = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                                           0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    std::array<uint32_t, 8> tx_done_us = {};
    inline static uint32_t pending_disconnect_ticks = 0U;

    /* Member functions */

    static HearingAid* get_by_con_handle(hci_con_handle_t handle);
    static HearingAid* get_by_cid(uint16_t cid);
    static HearingAid* get_by_conn_id(uint16_t conn_id);
    static HearingAid* get_by_cached_addr(bd_addr_t addr);
    static void set_other_side_ptrs();
    void assign_next_conn_id();
    bool is_connected();
    bool is_streaming();
    bool is_audio_busy();
    void set_process_busy();
    void unset_process_busy();
    void set_audio_busy();
    void unset_audio_busy();
    void set_data_langth();
    bool start_blocked_by_other();
    void send_acp_start();
    void send_acp_stop();
    void finish_stop();
    void send_acp_status(uint8_t status);
    bool send_volume(int8_t volume);
    void close_l2cap_for_recovery();
    void disconnect();
    void reset();
    const char* get_side_str();
};

} // namespace asha
