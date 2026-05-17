#ifndef MMUX_IN_H
#define MMUX_IN_H

#include <sys/poll.h>
#include <threading/daemons.h>
#include <base/prot_table.h>
#include <stdatomic.h>
#include <lownet/core.h>

typedef struct muxer_in muxer_in;

// mxfd_write and read can be the same for regular sockets
muxer_in* muxer_in_init(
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
