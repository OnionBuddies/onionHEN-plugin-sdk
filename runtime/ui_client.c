#include "ui_client_internal.h"

#include "client_internal.h"
#include "onion/ipc.h"
#include "onion/ui_protocol.h"

#include <stdlib.h>
#include <string.h>

static void put_u16(uint8_t *out, uint16_t value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

static void put_u32(uint8_t *out, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) out[i] = (uint8_t)(value >> (i * 8));
}

static void put_u64(uint8_t *out, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) out[i] = (uint8_t)(value >> (i * 8));
}

static uint64_t get_u64(const uint8_t *in) {
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i) value |= (uint64_t)in[i] << (i * 8);
    return value;
}

static onion_status client_ui_register(void *context, const void *document,
                                       size_t document_size,
                                       onion_ui_handle *out_handle) {
    if (!context || !document || !out_handle || document_size == 0 ||
        document_size > ONION_UI_DOCUMENT_MAX_ENCODED_SIZE ||
        document_size > ONION_PLUGIN_IPC_MAX_PAYLOAD) {
        return ONION_E_INVALID_ARGUMENT;
    }
    uint8_t handle_data[8];
    size_t response_size = 0;
    onion_status result = onion_client_request(
        (onion_client *)context, ONION_PLUGIN_IPC_UI_REGISTER,
        document, document_size, handle_data, sizeof(handle_data),
        &response_size);
    if (result != ONION_OK) return result;
    if (response_size != sizeof(handle_data)) return ONION_E_PROTOCOL;
    *out_handle = get_u64(handle_data);
    return *out_handle != 0 ? ONION_OK : ONION_E_PROTOCOL;
}

static onion_status client_ui_unregister(void *context, onion_ui_handle handle) {
    if (!context || handle == 0) return ONION_E_INVALID_ARGUMENT;
    uint8_t payload[8];
    put_u64(payload, handle);
    return onion_client_request((onion_client *)context,
                                ONION_PLUGIN_IPC_UI_UNREGISTER,
                                payload, sizeof(payload), NULL, 0, NULL);
}

static onion_status client_ui_set_value(void *context, onion_ui_handle handle,
                                        const char *node_id,
                                        onion_ui_value_type value_type,
                                        const char *value) {
    if (!context || handle == 0 || !node_id || !value) return ONION_E_INVALID_ARGUMENT;
    size_t id_size = strlen(node_id);
    size_t value_size = strlen(value);
    if (id_size == 0 || id_size >= ONION_UI_NODE_ID_MAX ||
        value_size >= ONION_UI_VALUE_MAX || value_type == ONION_UI_VALUE_NONE ||
        value_type > ONION_UI_VALUE_STRING) {
        return ONION_E_INVALID_ARGUMENT;
    }
    uint8_t payload[16u + ONION_UI_NODE_ID_MAX + ONION_UI_VALUE_MAX];
    put_u64(payload, handle);
    put_u32(payload + 8, (uint32_t)value_type);
    put_u16(payload + 12, (uint16_t)id_size);
    put_u16(payload + 14, (uint16_t)value_size);
    memcpy(payload + 16, node_id, id_size);
    memcpy(payload + 16 + id_size, value, value_size);
    return onion_client_request((onion_client *)context,
                                ONION_PLUGIN_IPC_UI_SET_VALUE,
                                payload, 16 + id_size + value_size,
                                NULL, 0, NULL);
}

onion_status onion_ui_client_make_services(onion_client *client,
                                           onion_ui_services_v1 *out_services) {
    if (!client || !client->initialized || !out_services)
        return ONION_E_INVALID_ARGUMENT;
    memset(out_services, 0, sizeof(*out_services));
    out_services->struct_size = sizeof(*out_services);
    out_services->abi_version = ONION_UI_ABI_VERSION;
    out_services->context = client;
    out_services->register_document = client_ui_register;
    out_services->unregister_document = client_ui_unregister;
    out_services->set_value = client_ui_set_value;
    return ONION_OK;
}
