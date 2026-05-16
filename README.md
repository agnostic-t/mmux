# MMUX

Project that provides simple mechanism for multiplexing data. 

With mmux you can do that:

```
Request (1) ---
              |
Data (2) --------> local mmux_in -> network -> mmux_out -> Servers
              |
Data (3) ------
```

All data is passing through 1 stream (or multiple, if you will implement this). MMUX operates with `socketpairs`, so you can easily inject your network transport or logic to the flow

## Installation

Before building the project you need to install [axle](https://github.com/agnostic-t/axle) build system.

## Building

Just run:

```sh
axle buld .
```

After build example binary will be stored in `.modules/main/bin/main`

## Example

For server:

```c
int my_new_channel_handler(
    muxer_out *mx,
    uint32_t channel_id,
    naddr_t target_addr,
    const uint8_t *first_data,
    size_t data_len,
    void *ctx
) {
    printf("[server][mux] new channel %d requests connection to %s:%d\n",
           channel_id, target_addr.ip.v4.ip, target_addr.ip.v4.port);

    ln_socket target_sck;
    ln_tsock_new(&target_sck);

    if (0 > ln_tsock_connectx(&target_sck, target_addr, 2000)) {
        printf("[server][mux] failed to connect to target\n");
        return -1;
    }

    return target_sck.fd.rfd;
}

int main(){
    ln_socket mx_server;
    ln_tsock_new(&mx_server);
    ln_tsock_bind(&mx_server, ln_uniq("127.0.0.1", 9000));
    ln_tsock_listen(&mx_server, 1);

    ln_socket mx_in_client;
    if (ln_wait_netfd(&mx_server.fd, POLLIN, -1) > 0){
        mx_in_client.fd.addr_len = sizeof(struct sockaddr_in);
        ln_tsock_accept4(&mx_server, &mx_in_client);
    } else return -1;

    muxer_out mx_out;
    muxer_out_init(
        &mx_out,
        mx_in_client.fd.rfd,
        mx_in_client.fd.rfd,
        my_new_channel_handler,
        NULL
    );

    muxer_out_run(&mx_out);

    while (true) {
        sleep(1);
    }

    printf("[server] exiting");

    muxer_out_end(&mx_out);
    ln_tsock_close(&mx_server);
    return 0;
}
```

For client:

```c
int main(){
    ln_socket mx_conn;
    ln_tsock_new(&mx_conn);
    if (0 > ln_tsock_connectx(
        &mx_conn, 
        ln_uniq("127.0.0.1", 9000), 
        2000
    )){
        fprintf(stderr, "[client] failed to connect to server\n");
        return -1;
    }
    
    muxer_in mx_in;
    muxer_in_init(&mx_in, mx_conn.fd.rfd, mx_conn.fd.rfd);
    muxer_in_run(&mx_in);
    
    int muxed_conn;
    muxer_in_newconn(&mx_in, muxed_conn, ln_uniq("127.0.0.1", 9001))
    
    ln_socket conn_sck;
    conn_sck.addr = mx_target_addr;
    conn_sck.fd.rfd = muxed_conns[i];

    ln_tsock_write(&conn_sck, "Hello", 5);
    if (0 >= ln_wait_netfd(&conn_sck.fd, POLLIN, 10000)){
        printf("[client][mux] failed to recv data from chan:%d\n", i);
        goto end;
    }

    char buf[256];
    ssize_t r = ln_tsock_read(&conn_sck, buf, sizeof(buf));
    if (r <= 0) {
        printf("[client][mux] chan:%d closed\n", i);
        goto end;
    }

    printf("[client][mux] got from chan:%d: %.*s\n", i, (int)r, buf);

end:
    muxer_in_end(&mx_in);
    ln_tsock_close(&mx_conn);
}
```
