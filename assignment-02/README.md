# Assignment 02 - Bidirectional Go-Back-N

Bidirectional Go-Back-N implementation for the course network emulator.

## Protocol

- Window size: 8 packets
- Sender buffer: 50 messages
- Cumulative acknowledgements piggybacked on data packets
- One timer per endpoint
- Checksum over the header and 20-byte payload
- Full outstanding-window retransmission on timeout

## Implementation

The protocol is implemented in `course/prog2.c`. It provides the eight A/B
entry points used by the course API. The tests include focused protocol cases
and a deterministic loss and corruption simulation.

## Build and test

```sh
make -C assignment-02
make -C assignment-02 test
```
