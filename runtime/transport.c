#include "onion/transport.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static void put_u16(uint8_t *out, uint16_t value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

static void put_u32(uint8_t *out, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) out[i] = (uint8_t)(value >> (i * 8));
}

static uint16_t get_u16(const uint8_t *in) {
    return (uint16_t)in[0] | ((uint16_t)in[1] << 8);
}

static uint32_t get_u32(const uint8_t *in) {
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) |
           ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 24);
}

static onion_status transfer(int fd, void *data, size_t size, bool sending) {
    size_t offset = 0;
    while (offset < size) {
        ssize_t result;
        if (sending) {
#ifdef MSG_NOSIGNAL
            result = send(fd, (const char *)data + offset,
                          size - offset, MSG_NOSIGNAL);
#else
            result = send(fd, (const char *)data + offset, size - offset, 0);
#endif
        } else {
            result = recv(fd, (char *)data + offset, size - offset, 0);
        }
        if (result == 0) {
            return ONION_E_IO;
        }
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            return ONION_E_IO;
        }
        offset += (size_t)result;
    }
    return ONION_OK;
}

onion_status onion_transport_send_frame(const onion_transport *transport,
                                        const onion_plugin_ipc_frame *frame) {
    if (!transport || !transport->send || !frame ||
        frame->magic != ONION_PLUGIN_IPC_MAGIC ||
        frame->version != ONION_PLUGIN_IPC_VERSION ||
        frame->channel != ONION_PLUGIN_IPC_CHANNEL ||
        frame->payload_size > ONION_PLUGIN_IPC_MAX_PAYLOAD ||
        (frame->payload_size > 0 && !frame->payload)) {
        return ONION_E_INVALID_ARGUMENT;
    }
    uint8_t header[ONION_PLUGIN_IPC_HEADER_SIZE];
    uint32_t raw_status = 0;
    memcpy(&raw_status, &frame->status, sizeof(raw_status));
    put_u32(header + 0, frame->magic);
    put_u16(header + 4, frame->version);
    put_u16(header + 6, frame->channel);
    put_u32(header + 8, frame->command);
    put_u32(header + 12, frame->request_id);
    put_u32(header + 16, raw_status);
    put_u32(header + 20, frame->payload_size);
    onion_status result = transport->send(transport->context, header, sizeof(header));
    if (result != ONION_OK || frame->payload_size == 0) {
        return result;
    }
    return transport->send(transport->context, frame->payload, frame->payload_size);
}

onion_status onion_transport_recv_frame(const onion_transport *transport,
                                        onion_plugin_ipc_frame *frame) {
    if (!transport || !transport->recv || !frame) {
        return ONION_E_INVALID_ARGUMENT;
    }
    uint8_t header[ONION_PLUGIN_IPC_HEADER_SIZE];
    onion_status result = transport->recv(transport->context, header, sizeof(header));
    if (result != ONION_OK) {
        return result;
    }
    frame->magic = get_u32(header + 0);
    frame->version = get_u16(header + 4);
    frame->channel = get_u16(header + 6);
    frame->command = get_u32(header + 8);
    frame->request_id = get_u32(header + 12);
    uint32_t raw_status = get_u32(header + 16);
    memcpy(&frame->status, &raw_status, sizeof(frame->status));
    frame->payload_size = get_u32(header + 20);
    if (frame->magic != ONION_PLUGIN_IPC_MAGIC ||
        frame->version != ONION_PLUGIN_IPC_VERSION ||
        frame->channel != ONION_PLUGIN_IPC_CHANNEL ||
        frame->payload_size > ONION_PLUGIN_IPC_MAX_PAYLOAD) {
        return ONION_E_PROTOCOL;
    }
    if (frame->payload_size == 0) {
        return ONION_OK;
    }
    if (!frame->payload || frame->payload_size > frame->payload_capacity) {
        uint8_t discard[256];
        uint32_t remaining = frame->payload_size;
        while (remaining > 0) {
            size_t chunk = remaining > sizeof(discard) ? sizeof(discard) : remaining;
            if (transport->recv(transport->context, discard, chunk) != ONION_OK) {
                return ONION_E_IO;
            }
            remaining -= (uint32_t)chunk;
        }
        return ONION_E_INVALID_ARGUMENT;
    }
    return transport->recv(transport->context, frame->payload, frame->payload_size);
}

static onion_status socket_send(void *context, const void *data, size_t size) {
    onion_socket_transport *state = (onion_socket_transport *)context;
    return transfer(state->fd, (void *)data, size, true);
}

static onion_status socket_recv(void *context, void *data, size_t size) {
    onion_socket_transport *state = (onion_socket_transport *)context;
    return transfer(state->fd, data, size, false);
}

static void socket_close(void *context) {
    onion_socket_transport *state = (onion_socket_transport *)context;
    if (state && state->owns_fd && state->fd >= 0) {
        close(state->fd);
        state->fd = -1;
    }
}

onion_status onion_socket_transport_init(onion_transport *transport,
                                         onion_socket_transport *state,
                                         int fd, bool owns_fd) {
    if (!transport || !state || fd < 0) {
        return ONION_E_INVALID_ARGUMENT;
    }
    state->fd = fd;
    state->owns_fd = owns_fd;
#ifdef SO_NOSIGPIPE
    int no_sigpipe = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE,
                     &no_sigpipe, sizeof(no_sigpipe));
#endif
    transport->context = state;
    transport->send = socket_send;
    transport->recv = socket_recv;
    transport->close = socket_close;
    return ONION_OK;
}

onion_status onion_socket_transport_connect(onion_transport *transport,
                                            onion_socket_transport *state,
                                            const char *path) {
    if (!transport || !state || !path || !path[0]) {
        return ONION_E_INVALID_ARGUMENT;
    }
    if (strlen(path) >= sizeof(((struct sockaddr_un *)0)->sun_path)) {
        return ONION_E_INVALID_ARGUMENT;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return ONION_E_IO;
    struct sockaddr_un address;
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path, strlen(path) + 1);
    const socklen_t address_size = (socklen_t)(
        offsetof(struct sockaddr_un, sun_path) + strlen(path) + 1);
    if (connect(fd, (const struct sockaddr *)&address, address_size) != 0) {
        close(fd);
        return ONION_E_IO;
    }
    return onion_socket_transport_init(transport, state, fd, true);
}

void onion_socket_transport_deinit(onion_transport *transport) {
    if (!transport) {
        return;
    }
    if (transport->close) {
        transport->close(transport->context);
    }
    memset(transport, 0, sizeof(*transport));
}
