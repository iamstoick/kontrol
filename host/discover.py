#!/usr/bin/env python3
"""kontrol-discover: LAN presence for Kontrol screens.

Toto's sockets cannot join multicast groups, so discovery lives
here on the host. Two modes sharing one multicast group:

  python3 discover.py --announce NAME PORT [--fp FP] [--count N]
  python3 discover.py --listen [--timeout S]

Announce multicasts {"kontrol": 1, "name": ..., "port": ...,
"fp": ...} every 2 s to 239.255.44.44:24802. Listen prints one
JSON peer per line as they arrive. Pair the fingerprint shown here
with `pair_verify` before trusting a peer.
"""

import argparse
import json
import socket
import struct
import sys
import time

GROUP = "239.255.44.44"
PORT = 24802
TTL = 1


def make_sock() -> socket.socket:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
    except (AttributeError, OSError):
        pass
    return s


def announce(name: str, port: int, fp: str, count: int) -> int:
    s = make_sock()
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, TTL)
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_LOOP, 1)
    msg = json.dumps(
        {"kontrol": 1, "name": name, "port": port, "fp": fp}
    ).encode()
    sent = 0
    n = 0
    while count == 0 or n < count:
        try:
            s.sendto(msg, (GROUP, PORT))
        except OSError as e:
            print(f"E: send failed: {e}", file=sys.stderr)
            return 1
        sent += 1
        n += 1
        if count == 0 or n < count:
            time.sleep(2)
    print(f"announced {sent} beacon(s) as {name}:{port}")
    return 0


def listen(timeout: float) -> int:
    s = make_sock()
    s.bind(("", PORT))
    mreq = struct.pack("4s4s", socket.inet_aton(GROUP),
                       socket.inet_aton("0.0.0.0"))
    try:
        s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, mreq)
    except OSError as e:
        print(f"E: multicast join failed: {e}", file=sys.stderr)
        return 1
    s.settimeout(0.5)
    seen = set()
    deadline = time.time() + timeout if timeout > 0 else None
    while deadline is None or time.time() < deadline:
        try:
            data, _ = s.recvfrom(65535)
        except socket.timeout:
            continue
        try:
            peer = json.loads(data.decode())
        except (ValueError, UnicodeDecodeError):
            continue
        if not isinstance(peer, dict) or peer.get("kontrol") != 1:
            continue
        key = (peer.get("name"), peer.get("port"))
        if key in seen:
            continue
        seen.add(key)
        print(json.dumps(peer, sort_keys=True))
        sys.stdout.flush()
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Kontrol LAN discovery")
    ap.add_argument("--announce", metavar="NAME",
                    help="announce this screen name")
    ap.add_argument("--port", type=int, default=24800,
                    help="kontrol server port (default 24800)")
    ap.add_argument("--fp", default="",
                    help="pairing fingerprint to advertise")
    ap.add_argument("--count", type=int, default=0,
                    help="beacons to send (0 = forever)")
    ap.add_argument("--listen", action="store_true",
                    help="listen for beacons")
    ap.add_argument("--timeout", type=float, default=10,
                    help="listen seconds, 0 = forever (default 10)")
    args = ap.parse_args()
    if args.listen:
        return listen(args.timeout)
    if args.announce:
        return announce(args.announce, args.port, args.fp, args.count)
    ap.print_usage(sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
