#ifndef MMUX_IN_H
#define MMUX_IN_H

#include <sys/poll.h>
#include <threading/daemons.h>
#include <base/prot_table.h>
#include <stdatomic.h>
#include <lownet/core.h>

#include "mux_base.h"

typedef struct {
    int app_fd; // FD, that app listens
    int mux_fd; // FD, that multiplexer listens

    naddr_t target_addr;
} _muxer_in_targ;

typedef struct {
    prot_table mx_targets; /* uint32_t(app_fd): _muxer_in_targ(target) */

    atomic_bool *is_running;
    mdaemon      daemon;

    int mxfd_write;
    int mxfd_read;

    // state machine
    mux_rx_state_t rx_state;

    mux_frame_hdr  rx_hdr; // buffer for read header
    size_t         rx_hdr_read; // how many bytes were read

    uint8_t        *rx_buffer; // buffer for payload
    size_t         rx_data_read; // how many bytes were send
} muxer_in;

// mxfd_write and read can be the same for regular sockets
int muxer_in_init(
    muxer_in *mx,
    int mxfd_write, // to what fd write data (from network)
    int mxfd_read   // from what fd read data (from network)
);

int muxer_in_end (muxer_in *mx);

int muxer_in_newconn(
    muxer_in *mx,
    int *rw_socket,
    naddr_t mx_target
);

int muxer_in_closeconn(muxer_in *mx, uint32_t *read_from);

int muxer_in_run(muxer_in *mx);

#endif
