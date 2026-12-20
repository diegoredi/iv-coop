/* Replaces ENet's enet_socket_send (renamed to enet_socket_send_raw at build time,
 * see CMakeLists.txt) with a version that lets the IV-COOP transport redirect
 * datagrams addressed to relayed peers through the single-port relay. */
#include "net/enet_send_hook.h"

ivcoop_enet_send_hook ivcoop_enet_send_hook_fn = 0;

int enet_socket_send (ENetSocket socket, const ENetAddress * address, const ENetBuffer * buffers, size_t bufferCount)
{
    ivcoop_enet_send_hook hook = ivcoop_enet_send_hook_fn;
    int result = 0;
    if (hook != 0 && address != 0 && hook (socket, address, buffers, bufferCount, & result))
        return result;
    return enet_socket_send_raw (socket, address, buffers, bufferCount);
}
