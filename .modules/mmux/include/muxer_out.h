#ifndef MMUX_OUT_H
#define MMUX_OUT_H

#include <sys/poll.h>
#include <threading/daemons.h>
#include <base/prot_table.h>
#include <stdatomic.h>
#include <lownet/core.h>

#include "mux_base.h"

struct muxer_out;

// EVENT-CALLBACK: it is called when first data comes to new channel_id.
// In `first_data` first bytes are stored. You can analyse them,
// connect to the remote server and return `fd` of the remote.
// You can return -1 and channel will be abondened
typedef int (*mux_on_new_chan_cb)(
    struct muxer_out *mx,
    uint32_t channel_id,
    naddr_t target_addr,
    const uint8_t *first_data,
    size_t data_len,
    void *user_ctx
);

typedef struct muxer_out {
    prot_table mx_targets; /* int(channel_id): int(target_fd) */

    atomic_bool *is_running;
    mdaemon      daemon;

    int mxfd_write;
    int mxfd_read;

    // State Machine
    mux_rx_state_t rx_state;
    mux_frame_hdr  rx_hdr;
    size_t         rx_hdr_read;
    uint8_t        *rx_buffer;
    size_t         rx_data_read;

    // Event handlers
    mux_on_new_chan_cb on_new_chan;
    void *user_ctx;
} muxer_out;

int muxer_out_init(
    muxer_out *mx,
    int mxfd_write,
    int mxfd_read,
    mux_on_new_chan_cb cb,
    void *user_ctx
);

int muxer_out_end(muxer_out *mx);
int muxer_out_run(muxer_out *mx);

#endif
