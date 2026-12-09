// Point d'entree Windows : equivalent de main.c (port windows-winusb de BTstack,
// (c) BlueKitchen GmbH, usage personnel / non commercial) + initialisation ASHA.
#include <windows.h>
#include <mmsystem.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "btstack_config.h"

extern "C" {
#include "ble/le_device_db_tlv.h"
#include "btstack_debug.h"
#include "btstack_chipset_realtek.h"
#include "btstack_event.h"
#include "btstack_memory.h"
#include "btstack_run_loop.h"
#include "btstack_run_loop_windows.h"
#include "btstack_stdin.h"
#include "btstack_stdin_windows.h"
#include "btstack_tlv_windows.h"
#include "hal_led.h"
#include "hci.h"
#include "hci_dump.h"
#include "hci_dump_windows_fs.h"
#include "hci_transport.h"
#include "hci_transport_usb.h"
}

#include "asha_audio.h"
#include "capture_win.hpp"
#include "hearing_aid.hpp"
#include "realtime_win.hpp"
#include "sync_win.hpp"
#include "win_glue.hpp"
#include "logger_win.hpp"

namespace asha
{
// Deux objets HearingAid (gauche / droite), comme dans main.cpp du Pico.
HearingAid ha_1 = HearingAid();
HearingAid ha_2 = HearingAid();
} // namespace asha

#define TLV_DB_PATH_PREFIX "btstack_"
#define TLV_DB_PATH_POSTFIX ".tlv"

// Taille des fragments ACL LE (0 = celle annoncee par le controleur).
// Lue par hci.c patche (voir CMakeLists.txt).
extern "C" uint16_t asha_le_acl_len_override = 0;

static btstack_packet_callback_registration_t hci_event_callback_registration;
static char tlv_db_path[100];
static const btstack_tlv_t* tlv_impl;
static btstack_tlv_windows_t tlv_context;
static bd_addr_t local_addr;
static bool shutdown_triggered = false;

static void packet_handler(uint8_t packet_type, uint16_t, uint8_t* packet, uint16_t)
{
    if (packet_type != HCI_EVENT_PACKET) return;
    if (hci_event_packet_get_type(packet) != BTSTACK_EVENT_STATE) return;
    switch (btstack_event_state_get_state(packet)) {
        case HCI_STATE_WORKING:
            gap_local_bd_addr(local_addr);
            asha::win::logf("BTstack up and running on %s.\n", bd_addr_to_str(local_addr));
            btstack_strcpy(tlv_db_path, sizeof(tlv_db_path), TLV_DB_PATH_PREFIX);
            btstack_strcat(tlv_db_path, sizeof(tlv_db_path), bd_addr_to_str_with_delimiter(local_addr, '-'));
            btstack_strcat(tlv_db_path, sizeof(tlv_db_path), TLV_DB_PATH_POSTFIX);
            tlv_impl = btstack_tlv_windows_init_instance(&tlv_context, tlv_db_path);
            btstack_tlv_set_instance(tlv_impl, &tlv_context);
            le_device_db_tlv_configure(tlv_impl, &tlv_context);
            break;
        case HCI_STATE_OFF:
            btstack_tlv_windows_deinit(&tlv_context);
            if (!shutdown_triggered) break;
            btstack_stdin_reset();
            asha::win::capture_stop();
            asha::win::logf("Au revoir.\n");
            asha::win::log_stop();
            std::exit(0);
            break;
        default:
            break;
    }
}

static void trigger_shutdown(void)
{
    if (shutdown_triggered) {
        asha::win::logf("Ctrl-C a nouveau : arret immediat.\n");
        asha::win::log_stop();
        std::exit(1);
    }
    asha::win::logf("Ctrl-C : arret propre (ACP Stop, deconnexion)...\n");
    shutdown_triggered = true;
    asha::win::request_shutdown();
}

// Touches pendant la capture : + / - volume (2 % par pression), m muet.
static void key_handler(char c)
{
    switch (c) {
        case '+': case '=': asha::win::capture_adjust_volume(2); break;
        case '-': case '_': asha::win::capture_adjust_volume(-2); break;
        case 'm': case 'M': asha::win::capture_toggle_mute(); break;
        default: break;
    }
}

static int led_state = 0;
extern "C" void hal_led_toggle(void)
{
    led_state = 1 - led_state;
}

// Cle Realtek sans firmware : la puce tourne sur sa ROM et ne remonte aucune
// publicite. Si les fichiers `rtl8761bu_fw` et `rtl8761bu_config` (ceux de
// linux-firmware, sans l'extension .bin) sont dans le dossier courant, BTstack
// les envoie a la puce au demarrage, comme le fait le pilote Windows.
static bool setup_realtek_firmware()
{
    FILE* f = std::fopen("rtl8761bu_fw", "rb");
    if (!f) {
        asha::win::logf("Realtek: fichier rtl8761bu_fw absent, pas de chargement de firmware.\n");
        return false;
    }
    std::fclose(f);
    // La cle (TP-Link, VID 0x37ad) n'est pas dans la table USB de BTstack.
    // On utilise l'identifiant generique du RTL8761BU : meme ROM (LMP 0x8761,
    // HCI rev 0x000b). BTstack verifie ensuite la version lue dans la puce.
    btstack_chipset_realtek_set_product_id(0x8771);
    btstack_chipset_realtek_set_firmware_folder_path(".");
    btstack_chipset_realtek_set_config_folder_path(".");
    hci_set_chipset(btstack_chipset_realtek_instance());
    hci_enable_custom_pre_init();
    asha::win::logf("Realtek: chargement du firmware active (rtl8761bu_fw).\n");
    return true;
}

static void usage()
{
    asha::win::logf(
        "asha-win : envoi ASHA vers aides auditives via une cle USB (WinUSB)\n"
        "\n"
        "  asha-win.exe [--capture [NOM]] [--tone [POURCENT]] [--forget] [--scan-all] [--le-acl-len N]\n"
        "\n"
        "  --tone [N]  envoie un signal de test 440 Hz tres faible. N (0-100,\n"
        "              defaut 30) simule la position du curseur de volume.\n"
        "              Sans cette option, aucun son n'est envoye (phase 1).\n"
        "  --forget    oublie les appairages enregistres et rescanne.\n"
        "  --scan-all  affiche toutes les publicites BLE recues (diagnostic).\n"
        "  --no-firmware  ne pas charger le firmware Realtek meme s'il est present.\n"
        "  --le-acl-len N  force la taille des fragments ACL LE (essai : 251).\n"
        "  --capture [NOM] envoie le son Windows (loopback WASAPI) du peripherique de\n"
        "              rendu dont le nom contient NOM (defaut : peripherique par defaut).\n"
        "              Le volume ASHA suit le curseur Windows de ce peripherique.\n"
        "  --volume N  avec --capture : volume fixe N %% (ignore le curseur Windows).\n"
        "  --max-volume N  plafond du curseur, en %% (defaut 70).\n"
        "  --follow-mute   le muet Windows du peripherique coupe aussi les aides.\n"
        "  --latency N     tampon de capture en ms (defaut 40, 20-300) : plus grand = plus\n"
        "                  robuste aux ralentissements de l'ordinateur, mais plus de retard.\n"
        "  --priority P    priorite du programme : idle (la plus basse), below, normal, above,\n"
        "                  high (defaut). above et high desactivent aussi la limitation d'energie.\n"
        "  --no-mmcss      n'inscrit pas les threads audio dans MMCSS (above/high).\n"
        "  --no-boost      equivaut a --priority normal --no-mmcss.\n"
        "  --no-auto-sync  desactive la compensation automatique du decalage gauche/droite.\n"
        "  --dig-thr N     seuil d'attenuation numerique, en pas ASHA (ex. -123 : volume le\n"
        "                  plus bas audible sur vos aides). Enregistre dans le .tlv.\n"
        "  --min-vol N     volume minimal, en pas ASHA (defaut -240). Enregistre aussi.\n"
        "  Pendant la capture : touches + / - (volume), m (muet), Ctrl-C (quitter).\n"
        "  --list-devices  liste les peripheriques de rendu et quitte.\n");
}

int main(int argc, char** argv)
{
    bool tone = false;
    bool use_firmware = true;
    asha::win::Priority prio = asha::win::Priority::High;
    bool mmcss = true;
    asha::win::CaptureOptions cap_opts;
    bool capture = false;
    int tone_percent = 30;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--tone")) {
            tone = true;
            if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9') {
                tone_percent = std::atoi(argv[++i]);
            }
        } else if (!std::strcmp(argv[i], "--le-acl-len") && i + 1 < argc) {
            asha_le_acl_len_override = (uint16_t)std::atoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--capture")) {
            capture = true;
            if (i + 1 < argc && std::strncmp(argv[i + 1], "--", 2) != 0) {
                cap_opts.device_filter = argv[++i];
            }
        } else if (!std::strcmp(argv[i], "--dig-thr") && i + 1 < argc) {
            asha::win::opt_dig_thr_steps = std::atoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--min-vol") && i + 1 < argc) {
            asha::win::opt_min_vol_steps = std::atoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--no-auto-sync")) {
            asha::win::sync_enable(false);
        } else if (!std::strcmp(argv[i], "--priority") && i + 1 < argc) {
            if (!asha::win::parse_priority(argv[++i], prio)) {
                asha::win::logf("Priorite inconnue : %s (idle, below, normal, above, high)\n", argv[i]);
                return 2;
            }
        } else if (!std::strcmp(argv[i], "--no-mmcss")) {
            mmcss = false;
        } else if (!std::strcmp(argv[i], "--no-boost")) {
            prio = asha::win::Priority::Normal;      // ancienne option : priorite normale
            mmcss = false;
        } else if (!std::strcmp(argv[i], "--latency") && i + 1 < argc) {
            cap_opts.latency_ms = std::atoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--follow-mute")) {
            cap_opts.follow_mute = true;
        } else if (!std::strcmp(argv[i], "--volume") && i + 1 < argc) {
            cap_opts.fixed_volume_percent = std::atoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--max-volume") && i + 1 < argc) {
            cap_opts.max_volume_percent = std::atoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--list-devices")) {
            asha::win::list_render_devices();
            return 0;
        } else if (!std::strcmp(argv[i], "--no-firmware")) {
            use_firmware = false;
        } else if (!std::strcmp(argv[i], "--scan-all")) {
            asha::win::scan_all = true;
        } else if (!std::strcmp(argv[i], "--forget")) {
            asha::win::forget_pairings = true;
        } else {
            usage();
            return std::strcmp(argv[i], "--help") == 0 ? 0 : 2;
        }
    }

    asha::win::log_start();   // journal asynchrone (voir logger_win.hpp)

    // Prevent stdout buffering
    std::setvbuf(stdout, NULL, _IONBF, 0);

    // Minuteries de 1 ms : indispensable pour la cadence audio de 20 ms.
    timeBeginPeriod(1);
    asha::win::boost_process(prio, mmcss);

    asha::win::logf("asha-win : BTstack/windows-winusb\n");

    asha_audio_init();
    asha::win::set_tone(tone, tone_percent);
    if (tone) {
        asha::win::logf("Signal de test 440 Hz active (curseur simule : %d %%).\n", tone_percent);
    }
    if (capture) {
        if (tone) {
            asha::win::logf("--capture et --tone sont incompatibles.\n");
            return 2;
        }
        if (cap_opts.max_volume_percent < 0) cap_opts.max_volume_percent = 0;
        if (cap_opts.max_volume_percent > 100) cap_opts.max_volume_percent = 100;
        if (cap_opts.fixed_volume_percent > cap_opts.max_volume_percent) {
            cap_opts.fixed_volume_percent = cap_opts.max_volume_percent;
        }
        if (!asha::win::capture_start(cap_opts)) {
            return 1;
        }
        asha::win::set_capture(true);
        if (cap_opts.fixed_volume_percent >= 0) {
            asha::win::logf("Volume fixe : %d %% (plafond %d %%).\n", cap_opts.fixed_volume_percent, cap_opts.max_volume_percent);
        } else {
            asha::win::logf("Volume ASHA = curseur Windows du peripherique capture (plafond %d %%).\n", cap_opts.max_volume_percent);
        }
    }

    btstack_memory_init();
    btstack_run_loop_init(btstack_run_loop_windows_get_instance());

    // journal HCI au format PacketLogger (lisible avec Wireshark)
    const char* pklg_path = "hci_dump.pklg";
    hci_dump_windows_fs_open(pklg_path, HCI_DUMP_PACKETLOGGER);
    hci_dump_init(hci_dump_windows_fs_get_instance());
    asha::win::logf("Packet Log: %s\n", pklg_path);

    hci_init(hci_transport_usb_instance(), NULL);

    if (use_firmware) {
        setup_realtek_firmware();
    }

    // doit etre enregistre AVANT les gestionnaires ASHA (configure le TLV)
    hci_event_callback_registration.callback = &packet_handler;
    hci_add_event_handler(&hci_event_callback_registration);

    btstack_stdin_windows_init();
    btstack_stdin_window_register_ctrl_c_callback(&trigger_shutdown);
    if (capture) {
        btstack_stdin_setup(&key_handler);
        asha::win::logf("Touches : + / - volume, m muet, Ctrl-C quitter.\n");
    }

    asha::win::bt_setup();

    btstack_run_loop_execute();
    return 0;
}
