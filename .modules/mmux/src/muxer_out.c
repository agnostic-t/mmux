#include "muxer_out.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/uio.h>
#include <errno.h>

#include "mux_base.h"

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

muxer_out *muxer_out_init(
    int mxfd_write, int mxfd_read,
    mux_on_new_chan_cb cb, void *user_ctx
){
    muxer_out *mx = malloc(sizeof *mx);
    if (!mx) return NULL;

    mx->mxfd_read = mxfd_read;
    mx->mxfd_write = mxfd_write;
    mx->on_new_chan = cb;
    mx->user_ctx = user_ctx;

    mx->rx_state = MUX_RX_STATE_HDR;
    mx->rx_hdr_read = 0;
    mx->rx_data_read = 0;
    mx->rx_buffer = malloc(MAX_PAYLOAD_SIZE);

    mx->daemon = (mdaemon){0};
    mx->is_running = &mx->daemon.is_running;

    if (prot_table_create(sizeof(int), sizeof(int), DYN_OWN_BOTH, &mx->mx_targets)){
        free(mx);
        return NULL;
    }

    return mx;
}

int muxer_out_end(muxer_out *mx){
    if (!mx) return -1;
    mx->is_running = NULL;
    daemon_stop(&mx->daemon);
    prot_table_end(&mx->mx_targets);
    if (mx->rx_buffer) free(mx->rx_buffer);
    return 0;
}

static bool _muxer_out_worker(void *_args) {
    muxer_out *mx = (muxer_out *)_args;
    struct pollfd pfds[MAX_CHANNELS + 1];
    int chan_ids[MAX_CHANNELS];
    char local_buffer[4096];

    while (atomic_load(mx->is_running)) {
        int nfds = 0;

        pfds[nfds].fd = mx->mxfd_read;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;

        dyn_pair *it = NULL;
        size_t    inx = 0;
        while ((it = prot_table_iterate(&mx->mx_targets, &inx))) {
            int target_fd = *(int *)it->second;
            pfds[nfds].fd = target_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            chan_ids[nfds] = *(int*)it->first;
            nfds++;
            if (nfds >= MAX_CHANNELS + 1) break;
        }

        int p_res = poll(pfds, nfds, 100);
        if (p_res <= 0) continue;

        // read from network
        if (pfds[0].revents & POLLIN) {
            if (mx->rx_state == MUX_RX_STATE_HDR) {
                ssize_t r = read(mx->mxfd_read, ((uint8_t*)&mx->rx_hdr) + mx->rx_hdr_read, sizeof(mux_frame_hdr) - mx->rx_hdr_read);
                if (r > 0) {
                    mx->rx_hdr_read += r;
                    if (mx->rx_hdr_read == sizeof(mux_frame_hdr)) {
                        if (mx->rx_hdr.data_size == 0) {
                            int *fd_ptr = prot_table_get(&mx->mx_targets, &mx->rx_hdr.channel_id);
                            if (fd_ptr) {
                                close(*fd_ptr);
                                prot_table_remove(&mx->mx_targets, &mx->rx_hdr.channel_id);
                            }
                            mx->rx_hdr_read = 0;
                            mx->rx_data_read = 0;
                        } else if (mx->rx_hdr.data_size > MAX_PAYLOAD_SIZE) {
                            atomic_store(mx->is_running, false);
                            break;
                        } else {
                            mx->rx_state = MUX_RX_STATE_DATA;
                            mx->rx_data_read = 0;
                        }
                    }
                } else if (r <= 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                    atomic_store(mx->is_running, false);
                    break;
                }
            }

            if (mx->rx_state == MUX_RX_STATE_DATA) {
                ssize_t r = read(
                    mx->mxfd_read,
                    mx->rx_buffer + mx->rx_data_read,
                    mx->rx_hdr.data_size - mx->rx_data_read
                );

                if (r > 0) {
                    mx->rx_data_read += r;
                    if (mx->rx_data_read == mx->rx_hdr.data_size) {

                        int *fd_ptr = prot_table_get(
                            &mx->mx_targets, &mx->rx_hdr.channel_id
                        );
                        int target_fd = -1;

                        if (!fd_ptr) {
                            naddr_t target_addr = ln_from_uint32(
                                mx->rx_hdr.target_ip,
                                ntohs(mx->rx_hdr.target_port)
                            );

                            if (mx->on_new_chan) {
                                target_fd = mx->on_new_chan(mx, mx->rx_hdr.channel_id, target_addr, mx->rx_buffer, mx->rx_hdr.data_size, mx->user_ctx);
                                if (target_fd >= 0) {
                                    prot_table_set(&mx->mx_targets, &mx->rx_hdr.channel_id, &target_fd);
                                }
                            }
                        } else {
                            target_fd = *fd_ptr;
                        }

                        if (target_fd >= 0) {
                            write(target_fd, mx->rx_buffer, mx->rx_hdr.data_size);
                        }

                        mx->rx_state = MUX_RX_STATE_HDR;
                        mx->rx_hdr_read = 0;
                        mx->rx_data_read = 0;
                    }
                } else if (r <= 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                    atomic_store(mx->is_running, false);
                    break;
                }
            }
        }

        for (int i = 1; i < nfds; i++) {
            if (!(pfds[i].revents & POLLIN)) continue;

            ssize_t r = read(pfds[i].fd, local_buffer, sizeof(local_buffer));

            if (r <= 0) {
                if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;

                mux_frame_hdr hdr = { .channel_id = chan_ids[i], .data_size = 0 };
                write(mx->mxfd_write, &hdr, sizeof(hdr));

                close(pfds[i].fd);
                prot_table_remove(&mx->mx_targets, &chan_ids[i]);
                continue;
            }

            mux_frame_hdr hdr = { .channel_id = chan_ids[i], .data_size = (uint32_t)r };
            struct iovec iov[2];
            iov[0].iov_base = &hdr;
            iov[0].iov_len  = sizeof(hdr);
            iov[1].iov_base = local_buffer;
            iov[1].iov_len  = (size_t)r;

            writev(mx->mxfd_write, iov, 2);
        }
    }
    return false;
}

int muxer_out_run(muxer_out *mx){
    daemon_run(&mx->daemon, false, _muxer_out_worker, mx);
    return 0;
}
