#include "onion/host_api.h"
#include "onion/transport.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static onion_status fd_send(void *context, const void *data, size_t size) {
    int fd = *(const int *)context;
    const uint8_t *bytes = (const uint8_t *)data;
    size_t offset = 0;
    while (offset < size) {
        ssize_t result = send(fd, bytes + offset, size - offset, 0);
        if (result <= 0) return ONION_E_IO;
        offset += (size_t)result;
    }
    return ONION_OK;
}

static onion_status fd_recv(void *context, void *data, size_t size) {
    int fd = *(const int *)context;
    uint8_t *bytes = (uint8_t *)data;
    size_t offset = 0;
    while (offset < size) {
        ssize_t result = recv(fd, bytes + offset, size - offset, 0);
        if (result <= 0) return ONION_E_IO;
        offset += (size_t)result;
    }
    return ONION_OK;
}

onion_status onion_plugin_ipc_send(int fd, onion_plugin_ipc_frame *frame) {
    if (fd < 0 || !frame) return ONION_E_INVALID_ARGUMENT;
    onion_transport transport = {&fd, fd_send, fd_recv, NULL};
    return onion_transport_send_frame(&transport, frame);
}

onion_status onion_plugin_ipc_recv(int fd, onion_plugin_ipc_frame *frame) {
    if (fd < 0 || !frame) return ONION_E_INVALID_ARGUMENT;
    onion_transport transport = {&fd, fd_send, fd_recv, NULL};
    return onion_transport_recv_frame(&transport, frame);
}

static onion_status send_payload(int fd, uint32_t command,
                                 const uint8_t *payload, size_t size) {
    if (fd < 0 || size > ONION_PLUGIN_IPC_MAX_PAYLOAD || (size > 0 && !payload)) {
        return ONION_E_INVALID_ARGUMENT;
    }
    onion_plugin_ipc_frame frame;
    memset(&frame, 0, sizeof(frame));
    frame.magic = ONION_PLUGIN_IPC_MAGIC;
    frame.version = ONION_PLUGIN_IPC_VERSION;
    frame.channel = ONION_PLUGIN_IPC_CHANNEL;
    frame.command = command;
    frame.request_id = 1;
    frame.status = 0;
    frame.payload_size = (uint32_t)size;
    frame.payload = (uint8_t *)payload;
    frame.payload_capacity = (uint32_t)size;
    return onion_plugin_ipc_send(fd, &frame);
}

onion_status onion_plugin_log(int fd, onion_log_level level, const char *message) {
    if (!message) return ONION_E_INVALID_ARGUMENT;
    size_t length = strlen(message);
    if (4u + length > ONION_PLUGIN_IPC_MAX_PAYLOAD) return ONION_E_INVALID_ARGUMENT;
    uint8_t stack_buf[4096];
    uint8_t *buf = stack_buf;
    if (4u + length > sizeof(stack_buf)) {
        buf = (uint8_t *)malloc(4u + length);
        if (!buf) return ONION_E_NO_MEMORY;
    }
    uint32_t raw_level = (uint32_t)level;
    for (unsigned i = 0; i < 4; ++i) buf[i] = (uint8_t)(raw_level >> (i * 8));
    if (length) memcpy(buf + 4u, message, length);
    onion_status result = send_payload(fd, ONION_PLUGIN_IPC_LOG, buf, 4u + length);
    if (buf != stack_buf) free(buf);
    return result;
}

onion_status onion_plugin_notify(int fd, const char *message) {
    if (!message) return ONION_E_INVALID_ARGUMENT;
    size_t length = strlen(message);
    if (length == 0 || length >= ONION_PLUGIN_IPC_MAX_PAYLOAD) {
        return ONION_E_INVALID_ARGUMENT;
    }
    return send_payload(fd, ONION_PLUGIN_IPC_NOTIFY,
                        (const uint8_t *)message, length);
}
