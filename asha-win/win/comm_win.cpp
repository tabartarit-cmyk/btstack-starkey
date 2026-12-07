// Remplace asha_comms.cpp (liaison serie USB avec l'application de controle du
// Pico) : ici les evenements sont simplement ecrits dans la console.
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include <pico/time.h>

#include "asha_comms.hpp"
#include "bt_status_err.hpp"

namespace asha
{
namespace comm
{

static const char* const event_names[] = {
    "ShortLog", "PicoASHAInit", "DeletePair", "RemoteConnected", "RemoteDisconnected",
    "DiscServices", "PairAndBond", "DLE", "DiscASHAChar", "ROPRead", "PSMRead",
    "DiscGAPChar", "DevNameRead", "DiscDISChar", "MfgRead", "ModelRead", "FWRead",
    "SWRead", "L2CAPCon", "L2CAPDiscon", "ASPNotEnable", "ACPStart", "ACPStop",
    "ACPStatus", "ASPStart", "ASPStop", "ASPError", "StreamReady", "StreamPause",
    "AudioVolume", "DiscMFIChar", "MfiBatteryRead", "MFIBatteryNotEnable",
    "G722EncTimings",
};
static_assert(sizeof(event_names) / sizeof(event_names[0])
              == (size_t)EventType::G722EncTimings + 1, "table des evenements");

static const char* status_type_name(StatusType t)
{
    switch (t) {
        case StatusType::StatusSuccess: return "ok";
        case StatusType::PAStatus:      return "PA";
        case StatusType::BtstackStatus: return "BT";
        case StatusType::ATTStatus:     return "ATT";
        case StatusType::L2CapStatus:   return "L2CAP";
        case StatusType::SMStatus:      return "SM";
        default:                        return "?";
    }
}

static double now_s() { return (double)time_us_64() / 1e6; }

EventPacket::EventPacket()
    : ev_type(EventType::ShortLog), status_type(StatusType::StatusSuccess), status(0), reason(0)
{
}

void init() {}
void usb_task() {}
bool usb_connected() { return false; }
void service_tx_queues() {}

void add_event_to_buffer(uint16_t const conn_id, EventPacket const& e)
{
    const unsigned idx = (unsigned)e.ev_type;
    const char* name = idx < sizeof(event_names) / sizeof(event_names[0]) ? event_names[idx] : "?";

    char detail[96] = "";
    switch (e.ev_type) {
        case EventType::ShortLog:
        case EventType::DevNameRead:
        case EventType::MfgRead:
        case EventType::ModelRead:
        case EventType::FWRead:
        case EventType::SWRead:
            std::snprintf(detail, sizeof detail, " \"%.31s\"", e.data.str);
            break;
        case EventType::PSMRead:
            std::snprintf(detail, sizeof detail, " psm=0x%02x", e.data.psm);
            break;
        case EventType::RemoteConnected:
            std::snprintf(detail, sizeof detail, " %02X:%02X:%02X:%02X:%02X:%02X handle=0x%04x",
                          e.data.conn_info.addr[0], e.data.conn_info.addr[1], e.data.conn_info.addr[2],
                          e.data.conn_info.addr[3], e.data.conn_info.addr[4], e.data.conn_info.addr[5],
                          e.data.conn_info.hci_handle);
            break;
        case EventType::DLE:
        case EventType::L2CAPCon:
            std::snprintf(detail, sizeof detail, " cid/val=%u", (unsigned)e.data.cid);
            break;
        case EventType::AudioVolume:
            std::snprintf(detail, sizeof detail, " vol=%d", (int)e.data.volume);
            break;
        default:
            break;
    }

    char status[64] = "";
    if (e.status_type != StatusType::StatusSuccess || e.status != 0) {
        if (e.status_type == StatusType::BtstackStatus) {
            std::snprintf(status, sizeof status, " [%s 0x%02x %s]", status_type_name(e.status_type),
                          e.status, bt_err_str(e.status));
        } else {
            std::snprintf(status, sizeof status, " [%s 0x%02x]", status_type_name(e.status_type), e.status);
        }
    }
    if (e.reason != 0) {
        char r[24];
        std::snprintf(r, sizeof r, " reason=0x%02x", e.reason);
        std::strncat(status, r, sizeof status - std::strlen(status) - 1);
    }

    std::printf("[%8.3f] aid#%u %s%s%s\n", now_s(), (unsigned)conn_id, name, detail, status);
    std::fflush(stdout);
}

void send_intro_packet(int8_t, uint16_t) {}
void send_usb_info_packet(USBInfo const&) {}
void send_phone_info_packet(PhoneInfo const&) {}
void send_remote_info_packet(RemoteInfo const&) {}

// Affiche les appareils auditifs vus en publicite (au plus 1 fois / 3 s chacun).
void send_advertising_packet(AdvertisingPacket const& ad)
{
    if (!ad.is_ha) return;
    struct Seen { uint8_t addr[6]; double t; };
    static Seen seen[16] = {};
    static int n = 0;
    const double t = now_s();
    for (int i = 0; i < n; ++i) {
        if (std::memcmp(seen[i].addr, ad.addr, 6) == 0) {
            if (t - seen[i].t < 3.0) return;
            seen[i].t = t;
            goto print;
        }
    }
    if (n < 16) { std::memcpy(seen[n].addr, ad.addr, 6); seen[n].t = t; ++n; }
print:
    std::printf("[%8.3f] scan: appareil ASHA %02X:%02X:%02X:%02X:%02X:%02X type=%u rssi=%d nom=\"%.27s\"\n",
                t, ad.addr[0], ad.addr[1], ad.addr[2], ad.addr[3], ad.addr[4], ad.addr[5],
                (unsigned)ad.addr_type, (int)(int8_t)ad.rssi, ad.name);
    std::fflush(stdout);
}

bool get_cmd_packet(HeaderPacket&, CmdPacket&) { return false; }
void send_cmd_resp(uint16_t const, CmdPacket const&) {}

void send_hci_reset() {}
void send_hci_packet(uint8_t, uint8_t, uint8_t*, uint16_t) {}
void send_hci_message(int, const char*, va_list) {}

} // namespace comm
} // namespace asha
