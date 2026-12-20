#!/usr/bin/env python3
"""IV-COOP UDP relay on a single port, so players never open ports.

Every game PC only sends *outbound* UDP to this server (one port, default 7788),
which routers and the Windows Firewall allow by default. Only that one UDP port
has to be forwarded to the relay machine.

  1. The host registers its session token from its ENet socket (REGISTER).
     The invite code then points to relay_ip:7788 + token.
  2. A joining client sends JOIN(token) from its ENet socket, then plain ENet
     packets to the same relay port. The relay assigns the client an id (cid).
  3. Client -> relay: raw ENet datagram, forwarded to the host as DATA(cid, bytes).
     Host -> relay: DATA(cid, bytes), forwarded raw to that client.
     On the host, IV-COOP unwraps DATA so ENet sees each cid as its own peer.

Control datagrams start with b"IVRL" + version + type (big-endian fields):
  REGISTER   (host -> relay)   token:u32
  REGISTERED (relay -> host)   token:u32 relay_port:u16 observed_ip:4s observed_port:u16
  ERROR      (relay -> peer)   token:u32 code:u8
  JOIN       (client -> relay) token:u32
  JOINED     (relay -> client) token:u32
  DATA       (host <-> relay)  cid:u16 payload...
  UNREGISTER (host -> relay)   token:u32

Only the Python standard library is used.
"""

from __future__ import annotations

import argparse
import asyncio
import ipaddress
import logging
import signal
import struct
import time
from dataclasses import dataclass, field

MAGIC = b"IVRL"
VERSION = 2
T_REGISTER, T_REGISTERED = 1, 2
T_ERROR = 5
T_JOIN, T_JOINED, T_DATA, T_UNREGISTER = 6, 7, 8, 9
ERR_TOO_MANY_SESSIONS, ERR_UNKNOWN_SESSION, ERR_SESSION_FULL, ERR_TOKEN_IN_USE = 2, 3, 4, 6

HEADER = struct.Struct("!4sBB")
U32 = struct.Struct("!I")
U16 = struct.Struct("!H")

SESSION_TIMEOUT_S = 30.0       # host keepalive (REGISTER) is sent every 5 s
CLIENT_IDLE_TIMEOUT_S = 60.0   # ENet pings every ~1 s while connected
MAX_CLIENTS_PER_SESSION = 16   # 3 players + slack for reconnects/rejected peers
MAX_SESSIONS_PER_IP = 4
MAX_SESSIONS = 256

log = logging.getLogger("ivcoop-relay")
Addr = tuple[str, int]


def pack(msg_type: int, body: bytes = b"") -> bytes:
    return HEADER.pack(MAGIC, VERSION, msg_type) + body


def parse(data: bytes) -> tuple[int, bytes] | None:
    if len(data) < HEADER.size:
        return None
    magic, version, msg_type = HEADER.unpack_from(data)
    if magic != MAGIC or version != VERSION:
        return None
    return msg_type, data[HEADER.size:]


@dataclass
class Client:
    cid: int
    addr: Addr
    last_seen: float = field(default_factory=time.monotonic)


@dataclass
class Session:
    token: int
    host_addr: Addr
    clients: dict[int, Client] = field(default_factory=dict)
    next_cid: int = 1
    last_register: float = field(default_factory=time.monotonic)


class Relay(asyncio.DatagramProtocol):
    def __init__(self) -> None:
        self.transport: asyncio.DatagramTransport | None = None
        self.port = 0
        self.sessions: dict[int, Session] = {}          # token -> session
        self.by_host: dict[Addr, Session] = {}          # host addr -> session
        self.by_client: dict[Addr, tuple[Session, Client]] = {}

    # ---- asyncio plumbing ------------------------------------------------
    def connection_made(self, transport) -> None:  # type: ignore[override]
        self.transport = transport
        self.port = transport.get_extra_info("sockname")[1]

    def error_received(self, exc: Exception) -> None:
        log.debug("socket error: %s", exc)

    def send(self, data: bytes, addr: Addr) -> None:
        if self.transport is not None:
            self.transport.sendto(data, addr)

    def datagram_received(self, data: bytes, addr) -> None:  # type: ignore[override]
        addr = (addr[0], addr[1])
        msg = parse(data)
        if msg is None:
            self._from_client(data, addr)
            return
        msg_type, body = msg
        if msg_type == T_DATA:
            self._from_host(body, addr)
        elif msg_type == T_REGISTER and len(body) >= 4:
            self._register(U32.unpack_from(body)[0], addr)
        elif msg_type == T_JOIN and len(body) >= 4:
            self._join(U32.unpack_from(body)[0], addr)
        elif msg_type == T_UNREGISTER and len(body) >= 4:
            session = self.sessions.get(U32.unpack_from(body)[0])
            if session and session.host_addr == addr:
                self._drop_session(session, "host stopped hosting")

    # ---- host side -------------------------------------------------------
    def _register(self, token: int, addr: Addr) -> None:
        session = self.sessions.get(token)
        if session and session.host_addr != addr:
            if session.host_addr[0] != addr[0]:
                self._error(addr, token, ERR_TOKEN_IN_USE)
                return
            # Same machine, new NAT mapping/port: move the session.
            self.by_host.pop(session.host_addr, None)
            session.host_addr = addr
            self.by_host[addr] = session
            log.info("session %08x: host moved to %s:%d", token, *addr)
        if session is None:
            if len(self.sessions) >= MAX_SESSIONS or \
                    sum(1 for s in self.sessions.values() if s.host_addr[0] == addr[0]) >= MAX_SESSIONS_PER_IP:
                self._error(addr, token, ERR_TOO_MANY_SESSIONS)
                return
            old = self.by_host.get(addr)
            if old is not None:  # same socket now hosts a new session
                self._drop_session(old, "replaced by a new session from the same host")
            session = Session(token=token, host_addr=addr)
            self.sessions[token] = session
            self.by_host[addr] = session
            log.info("session %08x registered by host %s:%d", token, *addr)
        session.last_register = time.monotonic()
        ip = ipaddress.IPv4Address(addr[0]).packed if _is_ipv4(addr[0]) else b"\0" * 4
        self.send(pack(T_REGISTERED, struct.pack("!IH4sH", token, self.port, ip, addr[1])), addr)

    def _from_host(self, body: bytes, addr: Addr) -> None:
        session = self.by_host.get(addr)
        if session is None or len(body) < 2:
            return
        client = session.clients.get(U16.unpack_from(body)[0])
        if client is None:
            return
        client.last_seen = time.monotonic()
        self.send(body[2:], client.addr)

    # ---- client side -----------------------------------------------------
    def _join(self, token: int, addr: Addr) -> None:
        session = self.sessions.get(token)
        if session is None:
            self._error(addr, token, ERR_UNKNOWN_SESSION)
            return
        if addr == session.host_addr:
            return
        known = self.by_client.get(addr)
        if known is not None and known[0] is not session:
            self._drop_client(known[0], known[1], "joined another session")
            known = None
        if known is None:
            if len(session.clients) >= MAX_CLIENTS_PER_SESSION:
                self._error(addr, token, ERR_SESSION_FULL)
                return
            cid = session.next_cid
            session.next_cid = cid % 0xFFFF + 1
            client = Client(cid=cid, addr=addr)
            session.clients[cid] = client
            self.by_client[addr] = (session, client)
            log.info("session %08x: client %s:%d joined as cid %d", token, addr[0], addr[1], cid)
        else:
            known[1].last_seen = time.monotonic()
        self.send(pack(T_JOINED, U32.pack(token)), addr)

    def _from_client(self, data: bytes, addr: Addr) -> None:
        known = self.by_client.get(addr)
        if known is None:
            return
        session, client = known
        client.last_seen = time.monotonic()
        self.send(pack(T_DATA, U16.pack(client.cid)) + data, session.host_addr)

    # ---- housekeeping ----------------------------------------------------
    def _error(self, addr: Addr, token: int, code: int) -> None:
        self.send(pack(T_ERROR, struct.pack("!IB", token, code)), addr)

    def tick(self) -> None:
        now = time.monotonic()
        for session in list(self.sessions.values()):
            if now - session.last_register > SESSION_TIMEOUT_S:
                self._drop_session(session, "host stopped sending keepalives")
                continue
            for client in list(session.clients.values()):
                if now - client.last_seen > CLIENT_IDLE_TIMEOUT_S:
                    self._drop_client(session, client, "idle")

    def _drop_client(self, session: Session, client: Client, reason: str) -> None:
        session.clients.pop(client.cid, None)
        self.by_client.pop(client.addr, None)
        log.info("session %08x: client %s:%d (cid %d) removed (%s)", session.token, client.addr[0],
                 client.addr[1], client.cid, reason)

    def _drop_session(self, session: Session, reason: str) -> None:
        for client in list(session.clients.values()):
            self._drop_client(session, client, "session closed")
        self.sessions.pop(session.token, None)
        if self.by_host.get(session.host_addr) is session:
            self.by_host.pop(session.host_addr, None)
        log.info("session %08x closed (%s)", session.token, reason)

    def close(self) -> None:
        for session in list(self.sessions.values()):
            self._drop_session(session, "relay shutdown")
        if self.transport is not None:
            self.transport.close()


def _is_ipv4(host: str) -> bool:
    try:
        ipaddress.IPv4Address(host)
        return True
    except ValueError:
        return False


async def run(bind: str, port: int, stop: asyncio.Event | None = None,
              ready: asyncio.Event | None = None, relay_out: list | None = None) -> None:
    loop = asyncio.get_running_loop()
    _, relay = await loop.create_datagram_endpoint(Relay, local_addr=(bind, port))
    log.info("IV-COOP relay listening on UDP %s:%d (single port)", bind, relay.port)
    if relay_out is not None:
        relay_out.append(relay)
    stop = stop or asyncio.Event()
    if ready is not None:
        ready.set()
    try:
        while not stop.is_set():
            try:
                await asyncio.wait_for(stop.wait(), timeout=1.0)
            except asyncio.TimeoutError:
                pass
            relay.tick()
    finally:
        relay.close()


def main() -> int:
    parser = argparse.ArgumentParser(description="IV-COOP single-port UDP relay")
    parser.add_argument("--bind", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=7788, help="UDP port (the only one to forward)")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO,
                        format="%(asctime)s %(levelname)s %(message)s")

    async def _main() -> None:
        stop = asyncio.Event()
        loop = asyncio.get_running_loop()
        for sig in (signal.SIGINT, signal.SIGTERM):
            try:
                loop.add_signal_handler(sig, stop.set)
            except (NotImplementedError, RuntimeError):
                pass
        await run(args.bind, args.port, stop)

    try:
        asyncio.run(_main())
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
