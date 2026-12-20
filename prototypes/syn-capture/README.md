# One-SYN capture prototype

This is a prototype, not product code. It answers one question of [the design document](../../docs/design.md), section 3.2: does a TCP knock, sent the engine's way, put exactly one SYN on the wire on Windows and macOS, with no retransmission? knockd invalidates an attempt on a stray hit, so one retransmitted SYN breaks a knock against it.

## What it does

- `knock-client.cpp` sends knocks the way the engine would: a non-blocking `connect()`, a wait of a given length, then `close()`. It builds on Windows, macOS and Linux and needs no privilege.
- `server.sh` runs on a Linux host with Docker, as a user in the `docker` group, without sudo. A throwaway container publishes ports 17100 to 17199, drops every segment to them inside its own network namespace, so that nothing answers and the client's system would retransmit, and records every TCP segment that arrives. `report` prints the SYN segments per port; `stop` removes the container.
- A positive control holds one socket open for seconds, to show that the capture does see retransmissions when they happen.

## Run it

On the Linux host, from a copy of this folder:

```bash
bash server.sh start
```

On each client, with the address of that host (here a documentation address):

```bash
clang++ -std=c++23 -O2 knock-client.cpp -o knock-client           # macOS or Linux
clang++ -std=c++23 -O2 knock-client.cpp -o knock-client.exe -lws2_32  # Windows
./knock-client 192.0.2.10 100 400 17101 17102 17103   # three knocks, closed after 100 ms
./knock-client 192.0.2.10 7000 0 17199                # the positive control
```

Then, on the Linux host:

```bash
bash server.sh report
bash server.sh stop
```

The container pulls `debian:stable` and installs `tcpdump` and `nftables` inside itself. I remove the image afterwards when the host did not have it before.

## What it showed

The results are in section 3.2 of the design document.
