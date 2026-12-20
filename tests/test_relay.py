"""Tests for the IV-COOP single-port UDP relay (src/server/ivcoop_relay.py) over real localhost sockets."""

from __future__ import annotations

import asyncio
import os
import socket
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src" / "server"))

import ivcoop_relay as relay  # noqa: E402


class RelayThread:
    def __init__(self) -> None:
        self.loop = asyncio.new_event_loop()
        self.stop: asyncio.Event | None = None
        self.relays: list = []
        ready = threading.Event()

        def runner() -> None:
            asyncio.set_event_loop(self.loop)

            async def main() -> None:
                self.stop = asyncio.Event()
                started = asyncio.Event()
                task = asyncio.ensure_future(relay.run("127.0.0.1", 0, self.stop, started, self.relays))
                await started.wait()
                ready.set()
                await task

            self.loop.run_until_complete(main())

        self.thread = threading.Thread(target=runner, daemon=True)
        self.thread.start()
        assert ready.wait(5)
        self.port = self.relays[0].port
        self.addr = ("127.0.0.1", self.port)

    def close(self) -> None:
        if self.stop is not None:
            self.loop.call_soon_threadsafe(self.stop.set)
        self.thread.join(5)


@pytest.fixture
def relay_server():
    server = RelayThread()
    yield server
    server.close()


def udp() -> socket.socket:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    s.settimeout(2)
    return s


def recv_control(sock: socket.socket, expected_type: int) -> bytes:
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        data, _ = sock.recvfrom(4096)
        msg = relay.parse(data)
        if msg and msg[0] == expected_type:
            return msg[1]
    raise AssertionError(f"no control message {expected_type}")


def register(host: socket.socket, addr, token: int) -> None:
    host.sendto(relay.pack(relay.T_REGISTER, struct.pack("!I", token)), addr)
    got_token, relay_port, _ip, observed_port = struct.unpack("!IH4sH", recv_control(host, relay.T_REGISTERED))
    assert got_token == token
    assert relay_port == addr[1]
    assert observed_port == host.getsockname()[1]


def join(client: socket.socket, addr, token: int) -> None:
    client.sendto(relay.pack(relay.T_JOIN, struct.pack("!I", token)), addr)
    assert struct.unpack("!I", recv_control(client, relay.T_JOINED))[0] == token


def recv_data(host: socket.socket) -> tuple[int, bytes]:
    body = recv_control(host, relay.T_DATA)
    return struct.unpack("!H", body[:2])[0], body[2:]


def send_data(host: socket.socket, addr, cid: int, payload: bytes) -> None:
    host.sendto(relay.pack(relay.T_DATA, struct.pack("!H", cid)) + payload, addr)


def test_control_codec_roundtrip():
    data = relay.pack(relay.T_JOIN, struct.pack("!I", 7))
    assert relay.parse(data) == (relay.T_JOIN, struct.pack("!I", 7))
    assert relay.parse(b"\x80\x00garbage") is None
    assert relay.parse(b"IVR") is None
    assert relay.parse(b"IVRL\x01\x01xxxx") is None  # old protocol version


def test_single_port_forwards_both_ways(relay_server):
    host, client = udp(), udp()
    token = 0x12345678
    register(host, relay_server.addr, token)
    join(client, relay_server.addr, token)

    client.sendto(b"enet-connect", relay_server.addr)
    cid, payload = recv_data(host)
    assert payload == b"enet-connect" and cid >= 1

    send_data(host, relay_server.addr, cid, b"enet-verify")
    data, src = client.recvfrom(4096)
    assert data == b"enet-verify" and src == relay_server.addr
    host.close()
    client.close()


def test_clients_get_distinct_ids_and_isolated_traffic(relay_server):
    host, c1, c2 = udp(), udp(), udp()
    token = 0x0BADF00D
    register(host, relay_server.addr, token)
    ids = {}
    for name, c in (("c1", c1), ("c2", c2)):
        join(c, relay_server.addr, token)
        c.sendto(name.encode(), relay_server.addr)
        cid, payload = recv_data(host)
        ids[payload.decode()] = cid
    assert ids["c1"] != ids["c2"]
    send_data(host, relay_server.addr, ids["c2"], b"only-c2")
    assert c2.recvfrom(4096)[0] == b"only-c2"
    c1.settimeout(0.3)
    with pytest.raises(socket.timeout):
        c1.recvfrom(4096)
    for s in (host, c1, c2):
        s.close()


def test_join_unknown_session_reports_error(relay_server):
    client = udp()
    client.sendto(relay.pack(relay.T_JOIN, struct.pack("!I", 99)), relay_server.addr)
    assert struct.unpack("!IB", recv_control(client, relay.T_ERROR)) == (99, relay.ERR_UNKNOWN_SESSION)
    client.close()


def test_unjoined_and_foreign_traffic_is_dropped(relay_server):
    host, client, stranger = udp(), udp(), udp()
    token = 0x01020304
    register(host, relay_server.addr, token)
    join(client, relay_server.addr, token)
    stranger.sendto(b"not-joined", relay_server.addr)                 # never joined
    send_data(stranger, relay_server.addr, 1, b"spoofed-from-stranger")  # not the host
    client.sendto(b"legit", relay_server.addr)
    assert recv_data(host)[1] == b"legit"
    client.settimeout(0.3)
    with pytest.raises(socket.timeout):
        client.recvfrom(4096)
    for s in (host, client, stranger):
        s.close()


def test_token_owned_by_another_ip_is_refused(relay_server):
    host = udp()
    register(host, relay_server.addr, 0xAAAA0001)
    r = relay_server.relays[0]
    session = r.sessions[0xAAAA0001]
    r.by_host.pop(session.host_addr)
    session.host_addr = ("10.9.9.9", 1)  # pretend another machine owns the token
    r.by_host[session.host_addr] = session
    other = udp()
    other.sendto(relay.pack(relay.T_REGISTER, struct.pack("!I", 0xAAAA0001)), relay_server.addr)
    assert struct.unpack("!IB", recv_control(other, relay.T_ERROR)) == (0xAAAA0001, relay.ERR_TOKEN_IN_USE)
    host.close()
    other.close()


def test_unregister_closes_session(relay_server):
    host, client = udp(), udp()
    token = 0x55AA55AA
    register(host, relay_server.addr, token)
    host.sendto(relay.pack(relay.T_UNREGISTER, struct.pack("!I", token)), relay_server.addr)
    time.sleep(0.1)
    client.sendto(relay.pack(relay.T_JOIN, struct.pack("!I", token)), relay_server.addr)
    assert struct.unpack("!IB", recv_control(client, relay.T_ERROR))[1] == relay.ERR_UNKNOWN_SESSION
    host.close()
    client.close()


TESTS_EXE = ROOT / "build" / "win32-release" / "Release" / "ivcoop_tests.exe"


@pytest.mark.skipif(not TESTS_EXE.is_file(), reason="C++ tests not built")
def test_game_runtime_connects_through_relay(relay_server):
    """End-to-end: the real CoopRuntime/ENet host and client join through the relay."""
    env = dict(os.environ, IVCOOP_TEST_RELAY=f"127.0.0.1:{relay_server.port}")
    result = subprocess.run([str(TESTS_EXE), "--relay-only"], env=env, capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "relay loopback passed" in result.stdout
