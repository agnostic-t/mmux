#ifndef MMUX_OUT_H
#define MMUX_OUT_H

#include <sys/poll.h>
#include <threading/daemons.h>
#include <base/prot_table.h>
#include <stdatomic.h>
#include <lownet/core.h>

typedef struct muxer_out muxer_out;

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

muxer_out *muxer_out_init(
    int mxfd_write,
    int mxfd_read,
    mux_on_new_chan_cb cb,
    void *user_ctx
);

int muxer_out_end(muxer_out *mx);
int muxer_out_run(muxer_out *mx);

#endif
