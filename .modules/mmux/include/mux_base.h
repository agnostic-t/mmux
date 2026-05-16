#ifndef MUX_BASE_H
#define MUX_BASE_H

#include <stdint.h>
#define MAX_CHANNELS 1024
#define MAX_PAYLOAD_SIZE 65536

typedef struct __attribute__((packed)) {
    uint32_t channel_id;
    uint32_t data_size;

    uint32_t target_ip;   // network order
    uint16_t target_port; // network order
} mux_frame_hdr;

typedef enum {
    MUX_RX_STATE_HDR,
    MUX_RX_STATE_DATA
} mux_rx_state_t;

#endif
