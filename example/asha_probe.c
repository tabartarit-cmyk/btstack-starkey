/*
 * asha_probe.c - sonde de compatibilite d'une cle USB Bluetooth pour ASHA.
 *
 * A placer dans btstack/example/ puis a ajouter a la liste des exemples de
 * port/windows-winusb/CMakeLists.txt. Elle interroge le controleur et affiche
 * ce qui compte pour un flux ASHA (paquets de 161 octets toutes les 20 ms,
 * deux appareils en parallele).
 *
 * NON TESTEE : ecrite sans pouvoir compiler contre BTstack.
 */
#include <stdio.h>
#include <stdint.h>
#include "btstack.h"

static btstack_packet_callback_registration_t hci_cb;
static int step;

/* resultats collectes */
static uint8_t  hci_version;
static uint16_t manufacturer;
static uint16_t hci_revision;
static uint16_t lmp_subversion;
static uint8_t  le_features[8];
static uint16_t le_acl_len;
static uint8_t  le_acl_num;
static uint16_t max_tx_octets;

static const char *hci_version_name(uint8_t v) {
    switch (v) {
        case 0x06: return "4.0";
        case 0x07: return "4.1";
        case 0x08: return "4.2";
        case 0x09: return "5.0";
        case 0x0a: return "5.1";
        case 0x0b: return "5.2";
        case 0x0c: return "5.3";
        case 0x0d: return "5.4";
        default:   return "?";
    }
}

static const char *manufacturer_name(uint16_t m) {
    switch (m) {
        case 0x0002: return "Intel";
        case 0x000a: return "CSR";
        case 0x000f: return "Broadcom";
        case 0x001d: return "Qualcomm";
        case 0x0046: return "MediaTek";
        case 0x005d: return "Realtek";
        case 0x0131: return "Cypress";
        default:     return "autre";
    }
}

static void print_summary(void) {
    int dle = (le_features[0] >> 5) & 1;  /* LE Data Packet Length Extension */
    int phy2m = (le_features[1] >> 0) & 1; /* LE 2M PHY */

    printf("\n===== RESULTAT DE LA SONDE =====\n");
    printf("Fabricant        : 0x%04x (%s)\n", manufacturer, manufacturer_name(manufacturer));
    printf("Version HCI      : 0x%02x (Bluetooth %s)\n", hci_version, hci_version_name(hci_version));
    printf("HCI revision     : 0x%04x   LMP subversion : 0x%04x  (notez-les: ils identifient la puce / le firmware)\n", hci_revision, lmp_subversion);
    printf("LE features      : %02x %02x %02x %02x %02x %02x %02x %02x\n",
           le_features[0], le_features[1], le_features[2], le_features[3],
           le_features[4], le_features[5], le_features[6], le_features[7]);
    printf("Extension de longueur de donnees (DLE) : %s\n", dle ? "OUI" : "NON");
    printf("PHY 2M           : %s\n", phy2m ? "oui" : "non");
    printf("Max TX octets    : %u (il en faut >= 165 pour un SDU ASHA sans fragmentation)\n", max_tx_octets);
    printf("Tampons ACP LE   : %u tampons de %u octets\n", le_acl_num, le_acl_len);

    printf("\n--- Verdict ---\n");
    printf("[%s] Bluetooth >= 4.2\n", hci_version >= 0x08 ? "OK" : "!!");
    printf("[%s] DLE present\n", dle ? "OK" : "!!");
    printf("[%s] Max TX octets >= 165\n", max_tx_octets >= 165 ? "OK" : "!!");
    printf("[%s] Au moins 3 tampons ACL LE (informatif)\n", le_acl_num >= 3 ? "OK" : "??");
    if (manufacturer == 0x005d) {
        printf("Realtek: si aucun firmware n'a ete charge, ces valeurs sont celles de la ROM\n"
               "et peuvent differer une fois le firmware charge.\n");
    }
    printf("Le nombre de connexions LE simultanees n'est pas rapporte par le\n"
           "controleur : le vrai test est la phase 1 avec les deux appareils.\n");
    printf("\nCtrl+C pour quitter.\n");
}

static void send_next(void) {
    switch (step++) {
        case 0: hci_send_cmd(&hci_read_local_version_information); break;
        case 1: hci_send_cmd(&hci_le_read_local_supported_features); break;
        case 2: hci_send_cmd(&hci_le_read_buffer_size); break;
        case 3: hci_send_cmd(&hci_le_read_maximum_data_length); break;
        default: print_summary(); break;
    }
}

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void) channel;
    (void) size;
    if (packet_type != HCI_EVENT_PACKET) return;

    switch (hci_event_packet_get_type(packet)) {
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) {
                printf("Controleur initialise, interrogation...\n");
                send_next();
            }
            break;

        case HCI_EVENT_COMMAND_COMPLETE: {
            const uint8_t *rp = hci_event_command_complete_get_return_parameters(packet);

            if (HCI_EVENT_IS_COMMAND_COMPLETE(packet, hci_read_local_version_information)) {
                /* status(1) hci_ver(1) hci_rev(2) lmp_ver(1) manuf(2) lmp_sub(2) */
                if (rp[0] == 0) {
                    hci_version  = rp[1];
                    hci_revision = (uint16_t)(rp[2] | (rp[3] << 8));
                    lmp_subversion = (uint16_t)(rp[7] | (rp[8] << 8));
                    manufacturer = (uint16_t)(rp[5] | (rp[6] << 8));
                }
                if (step == 1) send_next();
            } else if (HCI_EVENT_IS_COMMAND_COMPLETE(packet, hci_le_read_local_supported_features)) {
                if (rp[0] == 0) {
                    for (int i = 0; i < 8; i++) le_features[i] = rp[1 + i];
                }
                if (step == 2) send_next();
            } else if (HCI_EVENT_IS_COMMAND_COMPLETE(packet, hci_le_read_buffer_size)) {
                /* status(1) le_acl_len(2) le_acl_num(1) */
                if (rp[0] == 0) {
                    le_acl_len = (uint16_t)(rp[1] | (rp[2] << 8));
                    le_acl_num = rp[3];
                }
                if (step == 3) send_next();
            } else if (HCI_EVENT_IS_COMMAND_COMPLETE(packet, hci_le_read_maximum_data_length)) {
                /* status(1) maxTxOctets(2) maxTxTime(2) maxRxOctets(2) maxRxTime(2) */
                if (rp[0] == 0) {
                    max_tx_octets = (uint16_t)(rp[1] | (rp[2] << 8));
                }
                if (step == 4) send_next();
            }
            break;
        }
        default:
            break;
    }
}

int btstack_main(int argc, const char *argv[]);
int btstack_main(int argc, const char *argv[]) {
    (void) argc;
    (void) argv;

    hci_cb.callback = &packet_handler;
    hci_add_event_handler(&hci_cb);

    hci_power_control(HCI_POWER_ON);
    return 0;
}
