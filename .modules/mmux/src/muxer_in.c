#include "threading/daemons.h"
#include <errno.h>
#include <muxer_in.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/uio.h>

#include "mux_base.h"

typedef struct {
    int app_fd; // FD, that app listens
    int mux_fd; // FD, that multiplexer listens

    naddr_t target_addr;
} _muxer_in_targ;

typedef struct muxer_in {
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

muxer_in* muxer_in_init(int mxfd_write, int mxfd_read){
    if (mxfd_read < 0 || mxfd_write < 0) return NULL;

    muxer_in *mx = malloc(sizeof(*mx));
    if (!mx) return NULL;

    mx->mxfd_read = mxfd_read;
    mx->mxfd_write = mxfd_write;

    mx->daemon = (mdaemon){0};
    mx->is_running = &mx->daemon.is_running;

    if (prot_table_create(
        sizeof(uint32_t),
        sizeof(_muxer_in_targ),
        DYN_OWN_BOTH,
        &mx->mx_targets
    )){
        perror("[mux][in] init: prot_table_create failed");
        free(mx);
        return NULL;
    }

    mx->rx_state = MUX_RX_STATE_HDR;
    mx->rx_hdr_read = 0;
    mx->rx_data_read = 0;
    mx->rx_buffer = malloc(MAX_PAYLOAD_SIZE);
    if (!mx->rx_buffer) {
        free(mx);
        return NULL;
    }

    return mx;
}

int muxer_in_end (muxer_in *mx){
    if (!mx) return -1;

    mx->is_running = NULL;
    daemon_stop(&mx->daemon);
    prot_table_end(&mx->mx_targets);

    if (mx->rx_buffer) {
        free(mx->rx_buffer);
        mx->rx_buffer = NULL;
    }

    mx->mxfd_read = -1;
    mx->mxfd_write = -1;
    return 0;
}

int muxer_in_newconn(
    muxer_in *mx,
    int *rw_socket,
    naddr_t mx_target
){
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, sv) < 0){
        perror("[mux][in] newconn: failed to create socket pair");
        return -1;
    }

    *rw_socket = sv[0];

    _muxer_in_targ targ = {
        .target_addr = mx_target,
        .app_fd = sv[0],
        .mux_fd = sv[1]
    };

    prot_table_set(&mx->mx_targets, &targ.app_fd, &targ);
    return 0;
}

int muxer_in_closeconn(muxer_in *mx, uint32_t *app_fd){
    if (!mx || !app_fd) return -1;

    _muxer_in_targ *targ = prot_table_get(&mx->mx_targets, app_fd);
    if (!targ) return -1;

    close(targ->mux_fd);
    // close(targ->app_fd);

    prot_table_remove(&mx->mx_targets, app_fd);
    return 0;
}

static bool _muxer_worker(void *_args);

int muxer_in_run(muxer_in *mx){
    daemon_run(&mx->daemon, false, _muxer_worker, mx);

    return 0;
}

static bool _muxer_worker(void *_args) {
    muxer_in *mx = (muxer_in *)_args;
    struct pollfd pfds[MAX_CHANNELS + 1];
    uint32_t chan_ids[MAX_CHANNELS];
    char local_buffer[4096];

    while (mx->is_running && atomic_load(mx->is_running)) {
        int nfds = 0;

        pfds[nfds].fd = mx->mxfd_read;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;

        dyn_pair *it = NULL;
        size_t    inx = 0;
        while ((it = prot_table_iterate(&mx->mx_targets, &inx))) {
            _muxer_in_targ *targ = (_muxer_in_targ *)it->second;
            pfds[nfds].fd = targ->mux_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            chan_ids[nfds] = *(int*)it->first;
            nfds++;
            if (nfds >= MAX_CHANNELS + 1) break;
        }

        int p_res = poll(pfds, nfds, 100);
        if (p_res <= 0) continue;

        if (pfds[0].revents & POLLIN) {
            if (mx->rx_state == MUX_RX_STATE_HDR) {
                ssize_t r = read(mx->mxfd_read,
                                 ((uint8_t*)&mx->rx_hdr) + mx->rx_hdr_read,
                                 sizeof(mux_frame_hdr) - mx->rx_hdr_read);
                if (r > 0) {
                    mx->rx_hdr_read += r;
                    if (mx->rx_hdr_read == sizeof(mux_frame_hdr)) {

                        if (mx->rx_hdr.data_size == 0) {
                            uint32_t cid = mx->rx_hdr.channel_id;
                            muxer_in_closeconn(mx, &cid);

                            mx->rx_state = MUX_RX_STATE_HDR;
                            mx->rx_hdr_read = 0;
                            mx->rx_data_read = 0;
                        }
                        else if (mx->rx_hdr.data_size > MAX_PAYLOAD_SIZE) {
                            printf("[mux] payload too large, resetting connection!\n");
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
                ssize_t r = read(mx->mxfd_read,
                                 mx->rx_buffer + mx->rx_data_read,
                                 mx->rx_hdr.data_size - mx->rx_data_read);
                if (r > 0) {
                    mx->rx_data_read += r;
                    if (mx->rx_data_read == mx->rx_hdr.data_size) {
                        _muxer_in_targ *targ = prot_table_get(&mx->mx_targets, &mx->rx_hdr.channel_id);
                        if (targ) {
                            // NOTICE: potential bug with partial write with AF_UNIX
                            write(targ->mux_fd, mx->rx_buffer, mx->rx_hdr.data_size);
                        }

                        // reseting state machine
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

            _muxer_in_targ *targ = prot_table_get(&mx->mx_targets, &chan_ids[i]);

            if (r <= 0) {
                if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;

                mux_frame_hdr hdr;
                hdr.channel_id = chan_ids[i];
                hdr.data_size = 0;
                if (targ) {
                    hdr.target_ip = ln_to_uint32(&targ->target_addr);
                    hdr.target_port = htons(targ->target_addr.ip.v4.port);
                } else {
                    hdr.target_ip = 0;
                    hdr.target_port = 0;
                }

                write(mx->mxfd_write, &hdr, sizeof(hdr));
                muxer_in_closeconn(mx, &chan_ids[i]);
                continue;
            }

            mux_frame_hdr hdr;
            hdr.channel_id = chan_ids[i];
            hdr.data_size = (uint32_t)r;

            if (targ) {
                hdr.target_ip = ln_to_uint32(&targ->target_addr);
                hdr.target_port = htons(targ->target_addr.ip.v4.port);
            } else {
                hdr.target_ip = 0;
                hdr.target_port = 0;
            }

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
