//
// btstack_config.h pour asha-win (BTstack + cle USB WinUSB)
// Fonctions BLE reprises de la configuration du firmware Pico-ASHA.
//
#ifndef BTSTACK_CONFIG_H
#define BTSTACK_CONFIG_H

// Port Windows
#define HAVE_ASSERT
#define HAVE_BTSTACK_STDIN
#define HAVE_MALLOC
#define HAVE_POSIX_FILE_IO
#define HAVE_POSIX_TIME

// BLE uniquement (pas de Bluetooth classique)
#define ENABLE_BLE
#define ENABLE_LE_CENTRAL
#define ENABLE_LE_PERIPHERAL
#define ENABLE_LE_SECURE_CONNECTIONS
#define ENABLE_LE_DATA_LENGTH_EXTENSION
// Variante -legacyscan : scan LE classique au lieu du scan etendu
#ifndef ASHA_NO_EXT_ADV
#define ENABLE_LE_EXTENDED_ADVERTISING
#endif
#define ENABLE_LE_ENHANCED_CONNECTION_COMPLETE_EVENT
#define ENABLE_LE_PRIVACY_ADDRESS_RESOLUTION
#define ENABLE_L2CAP_LE_CREDIT_BASED_FLOW_CONTROL_MODE
#define ENABLE_GATT_FIND_INFORMATION_FOR_CCC_DISCOVERY
#define ENABLE_MICRO_ECC_FOR_LE_SECURE_CONNECTIONS
#define ENABLE_SOFTWARE_AES128

// Journaux dans hci_dump.pklg
#define ENABLE_LOG_ERROR
#define ENABLE_LOG_INFO
#define ENABLE_PRINTF_HEXDUMP

#define HCI_ACL_PAYLOAD_SIZE (255 + 4)

#define NVM_NUM_DEVICE_DB_ENTRIES 16
#define NVM_NUM_LINK_KEYS         16

#endif
