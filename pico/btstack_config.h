/*
 * simimod - BTstack settings for Bluetooth headphones (A2DP source,
 * Bluetooth Classic only).  ENABLE_CLASSIC comes from the SDK's
 * pico_btstack_classic library.  Sizes as in the Pico SDK's Bluetooth
 * examples (Raspberry Pi), trimmed to one connection.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_BTSTACK_CONFIG_H
#define SM_BTSTACK_CONFIG_H

#define HAVE_EMBEDDED_TIME_MS
#define HAVE_ASSERT
#define ENABLE_PRINTF_HEXDUMP	/* the SDK builds the stdout HCI dump (unused) */

#define HCI_OUTGOING_PRE_BUFFER_SIZE 4
#define HCI_ACL_PAYLOAD_SIZE (1691 + 4)
#define HCI_ACL_CHUNK_SIZE_ALIGNMENT 4
#define HCI_RESET_RESEND_TIMEOUT_MS 1000

#define MAX_NR_HCI_CONNECTIONS 1
#define MAX_NR_L2CAP_CHANNELS 4
#define MAX_NR_L2CAP_SERVICES 3
#define MAX_NR_SERVICE_RECORD_ITEMS 1
#define MAX_NR_AVDTP_CONNECTIONS 1
#define MAX_NR_AVDTP_STREAM_ENDPOINTS 1
#define MAX_NR_BTSTACK_LINK_KEY_DB_MEMORY_ENTRIES 0	/* simimod keeps the keys (on the card) */
#define NVM_NUM_LINK_KEYS 4				/* the SDK builds the TLV code too (unused) */

/* the CYW43 shares one bus between Wi-Fi and Bluetooth: little in flight */
/* packets in the chip at once: 4 x ~650 bytes fits its 4 KB host-to-
 * Bluetooth buffer with room for commands (more would overflow it) */
#define MAX_NR_CONTROLLER_ACL_BUFFERS 4
#define MAX_NR_CONTROLLER_SCO_PACKETS 0
#define ENABLE_HCI_CONTROLLER_TO_HOST_FLOW_CONTROL
#define HCI_HOST_ACL_PACKET_LEN 1024
#define HCI_HOST_ACL_PACKET_NUM 3
#define HCI_HOST_SCO_PACKET_LEN 0
#define HCI_HOST_SCO_PACKET_NUM 0

#endif
