#include "onion/client.h"
#include "client_internal.h"
#include "ui_client_internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static void put_u16(uint8_t *out, uint16_t value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

static void put_u32(uint8_t *out, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) out[i] = (uint8_t)(value >> (i * 8));
}

static int plugin_id_valid(const char *id) {
    const char *end = id ? (const char *)memchr(id, '\0', ONION_PLUGIN_ID_MAX) : NULL;
    if (!end || end == id) return 0;
    for (const unsigned char *cursor = (const unsigned char *)id;
         cursor != (const unsigned char *)end; ++cursor) {
        if (!(isalnum(*cursor) || *cursor == '_' || *cursor == '-' ||
              *cursor == '.')) return 0;
    }
    return 1;
}

static onion_status client_request_unlocked(
    onion_client *client, uint16_t command, const void *payload,
    size_t payload_size, uint8_t *out_buffer, uint32_t out_capacity,
    onion_plugin_ipc_frame *response) {
    onion_plugin_ipc_frame request;
    memset(&request, 0, sizeof(request));
    request.magic = ONION_PLUGIN_IPC_MAGIC;
    request.version = ONION_PLUGIN_IPC_VERSION;
    request.channel = ONION_PLUGIN_IPC_CHANNEL;
    request.command = command;
    if (client->next_request_id == 0) client->next_request_id = 1;
    request.request_id = client->next_request_id++;
    request.status = 0;
    request.payload_size = (uint32_t)payload_size;
    request.payload = (uint8_t *)payload;
    request.payload_capacity = (uint32_t)payload_size;

    memset(response, 0, sizeof(*response));
    response->payload = out_buffer;
    response->payload_capacity = out_capacity;

    onion_status result = onion_transport_send_frame(client->transport, &request);
    if (result == ONION_OK) result = onion_transport_recv_frame(client->transport, response);
    if (result != ONION_OK) return result;
    if (response->command != ONION_PLUGIN_IPC_RESPONSE ||
        response->request_id != request.request_id) {
        return ONION_E_PROTOCOL;
    }
    return ONION_OK;
}

static onion_status client_request(onion_client *client, uint16_t command,
                                   const void *payload, size_t payload_size,
                                   uint8_t *out_buffer, uint32_t out_capacity,
                                   onion_plugin_ipc_frame *response) {
    if (!client || !client->initialized || !client->transport || !response ||
        payload_size > ONION_PLUGIN_IPC_MAX_PAYLOAD ||
        (payload_size > 0 && !payload)) return ONION_E_NOT_INITIALIZED;
    pthread_mutex_lock(&client->mutex);
    onion_status result = client_request_unlocked(
        client, command, payload, payload_size, out_buffer, out_capacity,
        response);
    pthread_mutex_unlock(&client->mutex);
    return result;
}

onion_status onion_client_request(onion_client *client, uint16_t command,
                                  const void *payload, size_t payload_size,
                                  void *out_data, size_t out_capacity,
                                  size_t *out_size) {
    if (out_capacity > ONION_PLUGIN_IPC_MAX_PAYLOAD ||
        (out_capacity != 0 && !out_data)) {
        return ONION_E_INVALID_ARGUMENT;
    }
    uint8_t stack_buf[4096];
    uint8_t *recv_buf = stack_buf;
    uint32_t recv_cap = (uint32_t)sizeof(stack_buf);
    if (out_capacity > sizeof(stack_buf)) {
        recv_buf = (uint8_t *)out_data;
        recv_cap = (uint32_t)out_capacity;
    }
    onion_plugin_ipc_frame response;
    onion_status result = client_request(client, command, payload, payload_size,
                                         recv_buf, recv_cap, &response);
    if (result != ONION_OK) return result;
    if ((onion_status)response.status != ONION_OK) {
        return (onion_status)response.status;
    }
    if (response.payload_size > out_capacity) return ONION_E_INVALID_ARGUMENT;
    if (response.payload_size > 0 && recv_buf != out_data) {
        memcpy(out_data, recv_buf, response.payload_size);
    }
    if (out_size) *out_size = response.payload_size;
    return ONION_OK;
}

static onion_status service_log(void *context, onion_log_level level, const char *message) {
    uint32_t level_value = (uint32_t)level;
    size_t length = message ? strlen(message) : 0;
    if (length + 4u > ONION_PLUGIN_IPC_MAX_PAYLOAD) return ONION_E_INVALID_ARGUMENT;
    uint8_t stack_payload[4096];
    uint8_t *payload = stack_payload;
    if (4u + length > sizeof(stack_payload)) {
        payload = (uint8_t *)malloc(4u + length);
        if (!payload) return ONION_E_NO_MEMORY;
    }
    put_u32(payload, level_value);
    if (length) memcpy(payload + 4u, message, length);
    onion_status result = onion_client_request(
        (onion_client *)context, ONION_PLUGIN_IPC_LOG,
        payload, 4u + length, NULL, 0, NULL);
    if (payload != stack_payload) free(payload);
    return result;
}

static onion_status service_notify(void *context, const char *message) {
    size_t length = message ? strlen(message) : 0;
    if (!message || length == 0 || length >= ONION_PLUGIN_IPC_MAX_PAYLOAD) {
        return ONION_E_INVALID_ARGUMENT;
    }
    return onion_client_request((onion_client *)context, ONION_PLUGIN_IPC_NOTIFY,
                                message, length, NULL, 0, NULL);
}

static onion_status service_config_get(void *context, const char *key,
                                       char *value, size_t value_size) {
    if (!key || !value || value_size == 0) return ONION_E_INVALID_ARGUMENT;
    size_t key_size = strlen(key) + 1;
    if (key_size > ONION_PLUGIN_IPC_MAX_PAYLOAD) return ONION_E_INVALID_ARGUMENT;
    size_t size = 0;
    onion_status result = onion_client_request(
        (onion_client *)context, ONION_PLUGIN_IPC_CONFIG_GET,
        key, key_size, value, value_size - 1, &size);
    if (result != ONION_OK) return result;
    value[size] = '\0';
    return ONION_OK;
}

static onion_status service_config_set(void *context, const char *key, const char *value) {
    if (!key || !value) return ONION_E_INVALID_ARGUMENT;
    size_t key_size = strlen(key) + 1;
    size_t value_size = strlen(value) + 1;
    if (key_size + value_size > ONION_PLUGIN_IPC_MAX_PAYLOAD) return ONION_E_INVALID_ARGUMENT;
    uint8_t stack_payload[4096];
    uint8_t *payload = stack_payload;
    if (key_size + value_size > sizeof(stack_payload)) {
        payload = (uint8_t *)malloc(key_size + value_size);
        if (!payload) return ONION_E_NO_MEMORY;
    }
    memcpy(payload, key, key_size);
    memcpy(payload + key_size, value, value_size);
    onion_status result = onion_client_request(
        (onion_client *)context, ONION_PLUGIN_IPC_CONFIG_SET,
        payload, key_size + value_size, NULL, 0, NULL);
    if (payload != stack_payload) free(payload);
    return result;
}

static onion_status service_query_interface(void *context, const char *name,
                                            uint32_t min_version,
                                            void *out_interface,
                                            size_t interface_size) {
    if (!context || !name || !out_interface) return ONION_E_INVALID_ARGUMENT;
    onion_client *client = (onion_client *)context;
    if (!client->initialized) return ONION_E_NOT_INITIALIZED;
    pthread_mutex_lock(&client->mutex);
    const int ui_available = client->session_open &&
        (client->session_capabilities & ONION_PLUGIN_CAP_UI) != 0;
    pthread_mutex_unlock(&client->mutex);
    if (!ui_available) {
        return ONION_E_NOT_SUPPORTED;
    }
    if (strcmp(name, ONION_UI_SERVICE_NAME) != 0 ||
        min_version > ONION_UI_ABI_VERSION ||
        interface_size < sizeof(onion_ui_services_v1)) {
        return ONION_E_NOT_SUPPORTED;
    }
    return onion_ui_client_make_services(client,
                                         (onion_ui_services_v1 *)out_interface);
}

onion_status onion_client_init(onion_client *client, onion_transport *transport) {
    if (!client || !transport || !transport->send || !transport->recv) return ONION_E_INVALID_ARGUMENT;
    memset(client, 0, sizeof(*client));
    if (pthread_mutex_init(&client->mutex, NULL) != 0) return ONION_E_IO;
    client->transport = transport;
    client->next_request_id = 1;
    client->initialized = 1;
    return ONION_OK;
}

onion_status onion_client_open_session(
    onion_client *client, const onion_plugin_descriptor_v1 *descriptor) {
    const uint32_t known_capabilities =
        ONION_PLUGIN_CAP_NOTIFY | ONION_PLUGIN_CAP_IPC |
        ONION_PLUGIN_CAP_PROCESS | ONION_PLUGIN_CAP_INJECT |
        ONION_PLUGIN_CAP_KERNEL | ONION_PLUGIN_CAP_UI;
    if (!client || !client->initialized || !descriptor ||
        descriptor->struct_size < sizeof(*descriptor) ||
        descriptor->abi_version != ONION_PLUGIN_ABI_VERSION ||
        !plugin_id_valid(descriptor->plugin_id) ||
        (descriptor->capabilities & ~known_capabilities) != 0) {
        return ONION_E_INVALID_ARGUMENT;
    }
    const size_t id_size = strlen(descriptor->plugin_id);
    uint8_t payload[ONION_PLUGIN_IPC_HELLO_HEADER_SIZE + ONION_PLUGIN_ID_MAX];
    put_u32(payload, descriptor->abi_version);
    put_u32(payload + 4, descriptor->capabilities);
    put_u16(payload + 8, (uint16_t)id_size);
    put_u16(payload + 10, 0);
    memcpy(payload + ONION_PLUGIN_IPC_HELLO_HEADER_SIZE,
           descriptor->plugin_id, id_size);
    onion_plugin_ipc_frame response;
    pthread_mutex_lock(&client->mutex);
    if (client->session_open) {
        pthread_mutex_unlock(&client->mutex);
        return ONION_E_ALREADY_INITIALIZED;
    }
    onion_status result = client_request_unlocked(
        client, ONION_PLUGIN_IPC_HELLO, payload,
        ONION_PLUGIN_IPC_HELLO_HEADER_SIZE + id_size, NULL, 0, &response);
    if (result == ONION_OK) {
        result = (onion_status)response.status;
    }
    if (result == ONION_OK) {
        client->session_capabilities = descriptor->capabilities;
        client->session_open = 1;
    }
    pthread_mutex_unlock(&client->mutex);
    return result;
}

void onion_client_deinit(onion_client *client) {
    if (!client || !client->initialized) return;
    pthread_mutex_destroy(&client->mutex);
    client->transport = NULL;
    client->session_capabilities = 0;
    client->initialized = 0;
    client->session_open = 0;
}

onion_status onion_client_make_services(onion_client *client,
                                        onion_host_services_v1 *out_services) {
    if (!client || !client->initialized || !out_services) return ONION_E_INVALID_ARGUMENT;
    memset(out_services, 0, sizeof(*out_services));
    out_services->struct_size = sizeof(*out_services);
    out_services->abi_version = ONION_HOST_SERVICES_ABI_VERSION;
    out_services->context = client;
    out_services->log = service_log;
    out_services->notify = service_notify;
    out_services->config_get = service_config_get;
    out_services->config_set = service_config_set;
    out_services->query_interface = service_query_interface;
    return ONION_OK;
}

onion_status onion_client_ping(onion_client *client) {
    return onion_client_request(client, ONION_PLUGIN_IPC_PING, NULL, 0,
                                NULL, 0, NULL);
}
