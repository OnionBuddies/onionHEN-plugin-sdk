#pragma once

#include <stdint.h>

#define ONION_PLUGIN_IPC_MAGIC 0x50494E4Fu /* 'ONIP' (LE) */
#define ONION_PLUGIN_IPC_VERSION 1u
#define ONION_PLUGIN_IPC_CHANNEL 2u /* onion::wire::Channel::PluginSession */
#define ONION_PLUGIN_IPC_HEADER_SIZE 24u
#define ONION_PLUGIN_IPC_MAX_PAYLOAD (512u * 1024u)
#define ONION_PLUGIN_IPC_SOCKET_PATH "/system_tmp/onionhen/ipc/plugin_service"

enum onion_plugin_ipc_command {
    ONION_PLUGIN_IPC_PING = 1,
    ONION_PLUGIN_IPC_RESPONSE = 2,
    ONION_PLUGIN_IPC_LOG = 3,
    ONION_PLUGIN_IPC_NOTIFY = 4,
    ONION_PLUGIN_IPC_CONFIG_GET = 5,
    ONION_PLUGIN_IPC_CONFIG_SET = 6,
    ONION_PLUGIN_IPC_GET_STATUS = 7,
    ONION_PLUGIN_IPC_STOP = 8,
    ONION_PLUGIN_IPC_EVENT = 9,
    ONION_PLUGIN_IPC_UI_REGISTER = 10,
    ONION_PLUGIN_IPC_UI_UNREGISTER = 14,
    ONION_PLUGIN_IPC_UI_SET_VALUE = 15,
    ONION_PLUGIN_IPC_HELLO = 16
};

/* HELLO payload: plugin ABI, capabilities, ID length, reserved, then ID bytes. */
#define ONION_PLUGIN_IPC_HELLO_HEADER_SIZE 12u
#define ONION_PLUGIN_IPC_UI_EVENT_HEADER_SIZE 36u

/* Wire header matches onion::wire::FrameHeader (24 bytes, little-endian). */
typedef struct onion_plugin_ipc_frame {
    uint32_t magic;
    uint16_t version;
    uint16_t channel;
    uint32_t command;
    uint32_t request_id;
    int32_t status;
    uint32_t payload_size;
    uint8_t *payload;
    uint32_t payload_capacity;
} onion_plugin_ipc_frame;
