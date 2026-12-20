#pragma once

#include <enet/enet.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Original ENet socket send (renamed in the patched platform source). */
int enet_socket_send_raw (ENetSocket socket, const ENetAddress * address, const ENetBuffer * buffers, size_t bufferCount);

/* Return non-zero after handling the send yourself (storing ENet's expected result in
 * *result: bytes sent, 0 = would block, -1 = error); return 0 to send normally. */
typedef int (* ivcoop_enet_send_hook) (ENetSocket socket, const ENetAddress * address,
                                       const ENetBuffer * buffers, size_t bufferCount, int * result);

extern ivcoop_enet_send_hook ivcoop_enet_send_hook_fn;

#ifdef __cplusplus
}
#endif
