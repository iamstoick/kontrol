# kontrol — keyboard and mouse sharing, rewritten in Toto

Kontrol shares one keyboard and mouse across many machines: move the
pointer off the edge of the screen and the next machine takes over.
It is a rewrite in [Toto](https://github.com/iamstoick/toto)
(`.gzv` sources) of the abandoned Barrier 1.6 core: the wire
protocol, the server screen/link/alias/option configuration, the
server/client session handshake and packet flow, and clipboard/file
streaming. Platform input capture/injection stays behind a small
documented adapter seam (`lib/platform.gzv`).

Lineage: <https://github.com/debauchee/barrier> (GPL-2.0, fork of
Synergy 1.9). Kontrol keeps the protocol behavior; see
**Porting notes** below for the deliberate deviations.

## Layout

| Path | Contents |
| ---- | -------- |
| `toto.toml` | project manifest (`kontrol` 1.6.0, entry `main.gzv`) |
| `main.gzv` | loopback demo: self-check + live 127.0.0.1:24800 handshake |
| `lib/protocol.gzv` | greeting handshake, packet framing, all 1.6 message codecs |
| `lib/clipboard.gzv` | clipboard grab/streaming, file transfer, drag info |
| `lib/config.gzv` | screens, links, aliases, options, text-format parsing |
| `lib/session.gzv` | handshake, framed send/recv, routing, keepalive, TLS twins, reconnect policy, loopback/LAN listen |
| `lib/pairing.gzv` | first-connect pairing: fingerprints, `PAIR`/`PCFM`, verification |
| `lib/v2frame.gzv` | opt-in v2 envelope: magic, version, flags, length, FNV-1 checksum |
| `lib/doctor.gzv` | `kontrol.conf` diagnostics: one-sided/isolated/unreachable screens, unknown options |
| `lib/mdns.gzv` | mDNS: query builder, response parser, group join + announce, loopback-verified discovery |
| `lib/platform.gzv` | platform adapter seam + null adapter + pure-Toto X11 inject path |
| `lib/x11inject.gzv` | pure-Toto X11/XTEST injection: open, keysym map, key/button/motion/wheel replay |
| `lib/edge.gzv` | screen-edge detection from pointer position + screen sizes |
| `lib/console.gzv` | raw-mode stdin with escape-sequence key parsing |
| `lib/clipsync.gzv` | X selection read/write framed as `DCLP` for edge crossings |
| `lib/x11capture.gzv` | XInput2 capture event loop decoded to `PlatEvent`s |
| `checkconf.gzv` | `toto run checkconf.gzv` validates `kontrol.conf` in the directory |
| `kontrol.conf` | sample two-screen map matching the demo |
| `host/adapter/` | C input adapter daemon (`kontrol-adapter.c`) + frame spec (`PROTOCOL.md`) |
| `host/discover.py` | LAN multicast discovery (announce/listen) |
| `host/ui.py` | loopback operator dashboard (`/` + `/api/status`) |
| `tests/` | one `toto test` program per library module |

## Running

### 1. Build the Toto toolchain (once per machine)

All three OSes start the same way: install Rust via
[rustup](https://rustup.rs) (`rust-toolchain.toml` in the Toto
checkout pins version 1.100.0, so rustup selects it automatically),
then build from a Toto checkout:

```sh
git clone https://github.com/iamstoick/toto.git && cd toto
cargo build -p toto-cli
```

The binary lands at `target/debug/toto`; put it on your `PATH` or
call it by full path. What differs per OS is the system libraries
the binary links against (Toto's CI is Linux x86_64; macOS/ARM64
probes run alongside and Windows is informational only upstream).

**Linux** (Debian/Ubuntu) needs the database and directory client
libraries:

```sh
sudo apt install libpq-dev libsqlite3-dev default-libmysqlclient-dev libldap2-dev ldap-utils
cargo build -p toto-cli
```

Without root, download and extract just the two runtime debs this
project's build actually misses, then point the linker and loader
at them (verified on Ubuntu 26.04):

```sh
mkdir -p /tmp/dblibs/lib && cd /tmp/dblibs
apt-get download libpq5 libmysqlclient24
dpkg-deb -x libpq5_*.deb pq && dpkg-deb -x libmysqlclient24_*.deb my
cp pq/usr/lib/x86_64-linux-gnu/libpq.so.5* lib/
cp my/usr/lib/x86_64-linux-gnu/libmysqlclient.so.24* lib/
cp pq/usr/lib/x86_64-linux-gnu/libpq.so.5.18 lib/libpq.so
cp my/usr/lib/x86_64-linux-gnu/libmysqlclient.so.24.2.13 lib/libmysqlclient.so
export RUSTFLAGS="-L /tmp/dblibs/lib" LD_LIBRARY_PATH="/tmp/dblibs/lib"
cargo build -p toto-cli   # from a toto checkout
```

Keep `LD_LIBRARY_PATH=/tmp/dblibs/lib` set whenever you run the
`toto` binary built this way.

**macOS** needs only the Xcode command-line tools (system LibreSSL
plus sqlite3, which is all the Toto binary links against here —
the Postgres/MySQL/LDAP native modules are Linux-only upstream):

```sh
xcode-select --install
git clone https://github.com/iamstoick/toto.git && cd toto
cargo build -p toto-cli
```

If the build cannot find the system crypto, a Homebrew OpenSSL 3
(`brew install openssl@3`) is picked up as fallback by Toto's
build script.

**Windows** needs Rust plus the MSVC linker (Visual Studio Build
Tools with "Desktop development with C++"), then the same build
from a Developer Command Prompt or PowerShell:

```powershell
git clone https://github.com/iamstoick/toto.git; cd toto
cargo build -p toto-cli
```

No extra system libraries are needed on Windows. Note the
limitation below: sockets and TLS are unix-only in Toto's runtime,
so only part of this project runs there.

### 2. Get this project and run it (from the repo root)

```sh
git clone https://github.com/iamstoick/kontrol.git && cd kontrol
toto test        # 14 suites: protocol, clipboard, clipsync, config, session, pairing, v2frame, doctor, adapter, mdns, console, edge, x11inject, x11capture
toto run main.gzv  # self-check, then a live server+client exchange
toto lint main.gzv tests/test_protocol.gzv tests/test_clipboard.gzv \
  tests/test_config.gzv tests/test_session.gzv
toto fmt main.gzv lib/*.gzv tests/*.gzv
```

Expected results per OS:

| Command | Linux | macOS | Windows |
| ------- | ----- | ----- | ------- |
| `toto test` | 14 passed, 0 failed | 10 passed, 0 failed (the `x11inject`, `edge`, `clipsync`, `x11capture` suites are Linux-only: the X11 entry points exist only in Linux builds) | protocol, clipboard, config, doctor, v2frame pass; every other suite fails at check time (`E0301`: socket, terminal, X11, TLS, and crypto FFI names are unix-only upstream) |
| `toto run main.gzv` | loopback demo on 127.0.0.1:24800 | loopback demo on 127.0.0.1:24800 | not supported (same unix-only net runtime) |
| `toto lint` / `toto fmt` | clean | clean | clean |

`toto run` prints (verified transcript):

```text
Ok(PROTO-OK)
hello: 1.6
served: toto-client
Ok(SERVE-OK)
Ok(CLIENT-OK)
adapter: null
platform adapters: capture polls local input into PlatEvent; inject replays DMDN/DMUP/DMMV/DMRM/DMWM/DKDN/DKUP via pure-Toto X11/XTEST (lib/x11inject.gzv) or host unsafe extern C shims (Win32 SendInput, CGEvent, Wayland portal); GUI stays host-side (no Toto widget toolkit)
```

Exit code is `0` only when every check passes.

## Configuring the server and the client

The server owns one screen map that names every machine; each
client only needs to know its own screen name plus the server's
host and port. The bundled demo hardcodes `toto-server` /
`toto-client` on loopback — replace those with your own names (and
a reachable host instead of `127.0.0.1`) to run for real.

### Server: the screen map

Write a `kontrol.conf` (one statement per line, `#` starts a
comment, names are case-sensitive and contain no spaces):

```text
# which machines take part
screen office-pc
screen laptop

# moving off the right edge of office-pc reaches laptop (and back)
link office-pc right laptop
link laptop left office-pc

# laptop also answers to this name
alias portable laptop

# options are 4-letter option ids with decimal values
option SSWT 5
option CLPS 1
```

Load and validate it in Toto — unknown link targets, duplicate
screens, and bad lines are loud `Err`s, never silent defaults:

```gzv
let cfg: CfgConfig = cfg_parse(read_file("kontrol.conf"))?;
```

Hand the map, plus this machine's own screen name, to the session
layer. It listens (loopback by default, LAN on opt-in), runs the
greeting handshake, and rejects strangers itself: unknown names get
`EUNK`, wrong major versions get `EICV`, then the connection closes:

```gzv
let listener: int = sess_listen(24800, false)?;   // loopback (demo default)
let lan: int = sess_listen(24800, true)?;         // 0.0.0.0: whole LAN can connect
let acc: SessAccepted = sess_server_handshake(listener, "office-pc", cfg)?;
// acc.peer is the validated client name; acc.conn carries the packets.
```

The LAN bind is opt-in on purpose: it exposes the greeting to the
whole local network, so pair first (`pair_offer` / `pair_accept`)
and prefer the `sess_*_handshake_tls` twins past the demo.

Route input with `sess_route(cfg, active, dir)` and keep one
sequence counter per entry (`CINN`); periodic `CALV` both ways is
the keepalive, `sess_keepalive_due` / `sess_keepalive_dead` track it.
On X11 the direction comes from the pointer itself — no daemon:

```gzv
let dir: string = ed_check(display_handle, -1)?;  // "left"/"right"/"up"/"down"/""
let next: string = sess_route(cfg, active, dir);  // "" keeps this screen
```

`ed_check` reads `x11_query_pointer` against
`x11_screen_size`; enumerate stranger multi-screen layouts with
`ed_screens` and check each. Crossing to a peer also carries the
clipboard: `cs_export` frames the local X selection as `DCLP`,
and the entering side publishes the reassembled bytes with
`cs_import` after `CINN`.

Useful options (`option <CODE> <value>`):

| Code | Meaning |
| ---- | ------- |
| `CLPS` | clipboard sharing on (`1`) / off (`0`) |
| `SSVR` | screensaver sync on (`1`) / off (`0`) |
| `SSWT` | screen-switch delay |
| `SSCM` / `SSCS` | switch corners mask / corner size |
| `SSTT` | double-tap to switch |
| `SSNS` / `SSNC` / `SSNA` | require Shift / Control / Alt held to switch |
| `MDLT` | relative (vs absolute) mouse moves |
| `HART` | heartbeat interval |
| `HDCL` / `HDNL` / `HDSL` | half-duplex Caps / Num / Scroll Lock |

### Client: name plus server address

A client needs no map — just its screen name (which must equal a
server screen or one of its aliases) and where the server listens:

```gzv
let c: SessConn = sess_client_handshake("192.168.1.10", 24800, "laptop")?;
// c.conn carries the packets; c.major/c.minor are the agreed version.
```

After the handshake the client reports its geometry when asked
(`QINF` → answer with a `DINF` built by `proto_enc_info`), then
receives `CINN`/`DMDN`/`DKDN`/… input packets and `DSOP` option
lists, and sends clipboard `DCLP` chunks and its own `CALV`
replies. Encoding and reassembly helpers live in
`lib/protocol.gzv` and `lib/clipboard.gzv`; see the API sketch
below. Real key/mouse injection stays behind the
`lib/platform.gzv` adapter seam.

## Security

Barrier trusted the LAN; Kontrol does not. The demo speaks
plaintext, which is a loopback-only convenience — deployments use
these two layers:

- **Pair first.** `pair_fingerprint(name)` is the hex SHA-256 of
  the screen name; `pair_cert_fp(pem)` fingerprints the actual
  TLS certificate, which is what deployments should compare.
  Exchange fingerprints out of band, confirm the peer's with
  `pair_verify`, and run the `PAIR`/`PCFM` handshake
  (`pair_offer` / `pair_accept`, or `pair_reject`). Keep the
  confirmed list in a file you manage — Toto has no keyring, so
  the trust store is deliberately host-side.
- **TLS always.** `sess_server_handshake_tls` /
  `sess_client_handshake_tls` run the identical greeting over an
  upgraded socket (PEM certificate plus key on the server, the CA
  on the client); the TLS itself is full client+server from
  `gzv.std/tls`, no stubs. The plaintext `sess_*_handshake`
  twins exist for the demo and for tests, not for deployment.
- **Capture and clipboard are sensitive.** `x11_capture_start` /
  `x11_capture_next` observe every keystroke as the user and
  `x11_clipboard_read` / `x11_clipboard_write` see and replace
  clipboard contents — running a program with X11 access trusts
  it exactly as much as running it at all. Do not run untrusted
  programs on a machine where you care about input integrity,
  clipboard secrecy, or keystroke privacy.

## Reliability

- **Reconnect.** `sess_backoff_ms(attempt)` gives 500 ms doubling
  to a 30 s cap (add jitter at the call site);
  `sess_should_retry(attempt, max)` gates the attempts.
- **Keepalive.** `CALV` both ways on every connection;
  `sess_keepalive_due` / `sess_keepalive_dead` track it.
- **Checksums.** `lib/v2frame.gzv` offers an opt-in envelope —
  `K2` magic, version, capability flags, length, FNV-1 checksum —
  for clipboard and file payloads on lossy links. v1 framing
  stays the default for interop.
- **UTF-8.** `clip_check_utf8` strictly validates clipboard and
  file bytes (overlongs, surrogates, and codepoints past U+10FFFF
  are loud errors); `clip_text_utf8` decodes validated bytes to
  real text and `clip_enc_text` encodes it back
  (`"caf\u{E9}"` round-trips). `clip_compress` / `clip_decompress`
  wrap payloads in gzip when they compress well.
- **Discovery.** `lib/mdns.gzv` queries, parses, joins
  (`mdns_join`), and advertises (`mdns_enc_announce` /
  `mdns_announce`: PTR + SRV + TXT + A to `224.0.0.251`) in pure
  Toto; live multicast is verified on loopback. Bind with
  `mdns_bind(true)` on a real LAN so group replies can reach the
  socket. Confirm advertised fingerprints with `pair_verify`
  before trusting a peer.

## Host adapters (what pure Toto cannot do)

- **Input on other platforms.** X11 injection
  (`lib/x11inject.gzv`, surfaced as `plat_x11_open` /
  `plat_x11_emit` / `plat_x11_close`), screen-edge detection
  (`lib/edge.gzv`), clipboard sharing (`lib/clipsync.gzv`), and
  input capture (`lib/x11capture.gzv`: XInput2 key/button/motion
  frames decoded to `PlatEvent`s with Barrier modifier bits) are
  all pure Toto now, each verified live against a real X server.
  The `host/adapter` daemon stays as the no-XInput2 fallback and
  reference — nothing else on X11 needs it. Win32 (`SendInput`),
  macOS (`CGEvent`), and Wayland (forbidden by design; needs the
  InputCapture portal plus compositor-side pieces) are still
  host-side. The protocol core that talks to a daemon over
  loopback lives in `lib/adapter.gzv`.
- **Operator input.** `lib/console.gzv` reads the controlling
  terminal in raw mode (`term_make_raw` + `read_bytes`) and parses
  arrows, Home/End, F1-F4, and plain bytes into keys — the
  no-toolkit operator surface alongside `kontrol.conf`.
- **Discovery fallback.** Standard mDNS (query + advertise) is
  pure Toto now. `host/discover.py` remains for the custom
  fingerprint-beacon group (`239.255.44.44:24802`), and static
  server addresses (as in the client example above) still work
  with no multicast at all.
- **Interface.** There is no widget toolkit; `kontrol.conf` plus
  `toto run checkconf.gzv` (or the `host/ui.py` dashboard) is the
  operator surface.

## Host tools

Three small host programs cover what pure Toto cannot do. They live
in `host/` and are plain C99 + stdlib-only Python 3 (no third-party
dependencies).

### Input adapter daemon (`host/adapter/`)

`kontrol-adapter` owns capture and injection over X11/XTEST and
speaks the adapter frame protocol (`PROTOCOL.md`) on 127.0.0.1:24801,
where `lib/adapter.gzv` meets it. Pure Toto (`lib/x11inject.gzv`
plus `lib/x11capture.gzv`) supersedes it on XInput2-capable X11;
it stays as the fallback for older servers and as the documented
reference. Build (Debian/Ubuntu):

```sh
sudo apt install libxtst-dev   # or extract the headers like the Toto workaround above
gcc -O2 -Wall -Wextra -o kontrol-adapter kontrol-adapter.c -lXtst -lX11
./kontrol-adapter [--port 24801] [--display :0] [--once]
```

No X handy? `./kontrol-adapter --selftest [port]` exercises the
whole framing path (accept one frame, answer the hello) with no
display. Capture in poll mode covers motion, held buttons 1-3, and
key down/up with Barrier modifier masks; wheel capture needs
XInput2 events (documented in `PROTOCOL.md`) while wheel injection
works. Verified here: clean `-Wall -Wextra` build, framing
round-trip, and an injected motion echoed back through a real X
server at exactly the sent coordinates.

### LAN discovery (`host/discover.py`)

Multicast beacons Toto cannot send itself:

```sh
python3 discover.py --announce laptop --port 24800 --fp FINGERPRINT
python3 discover.py --listen --timeout 10   # one JSON peer per line
```

Group `239.255.44.44:24802`, JSON `{"kontrol": 1, "name", "port",
"fp"}`. Confirm the advertised fingerprint with `pair_verify`
before trusting a peer.

### Operator dashboard (`host/ui.py`)

Loopback-only status page (no toolkit needed):

```sh
python3 ui.py [--conf kontrol.conf] [--toto toto] [--port 24803]
```

`GET /` renders the config, the live `checkconf` verdict, and next
steps; `GET /api/status` returns the same as JSON. Needs `toto` on
`PATH` (or `--toto`) plus the usual `LD_LIBRARY_PATH`.

## API sketch

```gzv
import "lib/protocol.gzv";
import "lib/session.gzv";
import "lib/edge.gzv";
import "lib/x11capture.gzv";
import "lib/x11inject.gzv";

// one framed mouse-move payload, then onto the wire:
let payload: Array<int> = proto_enc_mouse_move("DMMV", 100, 200)?;
sess_send_packet(conn, payload)?;

// grow a server config and route leaving the current screen right:
let cfg: CfgConfig = cfg_parse(read_file("kontrol.conf"))?;
let next: string = sess_route(cfg, active, "right");

// on X11 the direction is sensed, and input is captured, in pure Toto:
let h: int = xi_open_checked("")?;
let dir: string = ed_check(h, -1)?;
let ev: PlatEvent = xc_poll(h, 50)?;   // "idle" when nothing happened
if ev.kind == "key-down" {
    xi_key(h, ev.key, true)?;
}
```

`lib/session.gzv` also ships `sess_tls_server` / `sess_tls_client`
(plus framed TLS send/recv twins) that upgrade a connected socket via
`gzv.std/tls`; they are compile-checked, not exercised by the demo
(the demo has no certificates).

## Porting notes

- **Loopback by default, LAN on opt-in.** `sess_listen(port,
  false)` binds `127.0.0.1` (what the demo uses);
  `sess_listen(port, true)` binds `0.0.0.0` via
  `net_tcp_listen_any`, and `mdns_bind(true)` does the same for
  UDP via `net_udp_bind_any`. The LAN surface is deliberately
  opt-in — pair first and prefer TLS past the demo.
- **Platform I/O is a seam, not a stub.** X11 injection,
  screen-edge sensing, clipboard sharing, and XInput2 capture are
  pure Toto (`lib/x11inject.gzv`, `lib/edge.gzv`,
  `lib/clipsync.gzv`, `lib/x11capture.gzv` call the runtime's
  `toto_rt_x11_*` entry points through `gzv.std/ffi` — user
  modules must not redeclare them, that is `E0311`). Capturing
  input on Win32 `SendInput`, CGEvent, or a Wayland portal is
  still host-side: `lib/platform.gzv` defines the
  `PlatEvent`/`PlatCaps` contract and a null adapter, with the
  session layer unchanged.
- **No GUI.** There is no Toto widget toolkit; server configuration
  is the line-based format in `lib/config.gzv`, not the Qt dialogs.
- **Byte order normalized.** Multi-byte integers are big-endian
  everywhere (`%2i`/`%4i` NBO). The one C++ path that stages a
  host-order sequence number in clipboard chunks re-encodes it as
  big-endian on the wire here, matching `ProtocolUtil::writef`.
- **`%s` is length-prefixed.** Every `%s` field (the hello-back
  screen name, `DCLP`/`DFTR` data, `DDRG` paths) travels as a u32
  big-endian length plus raw bytes — there are no delimiters, so
  receivers read exact lengths and can never over- or under-read
  into the next message.
- **Text.** Toto strings are UTF-8: `gzv.std/bytes` now ships
  `bytes_utf8_encode` / `bytes_utf8_decode` plus `\u{HEX}`
  escapes, so `clip_text_utf8` / `clip_enc_text` carry multibyte
  clipboard text end to end. Screen names, config text, and drag
  paths stay ASCII-only and fail loudly otherwise (the 1.6 wire
  has no encoding negotiation); `clip_check_utf8` still guards
  the raw-byte path.
- **Protocol scope.** 1.6 messages are implemented; the 1.0-only
  key formats (`DKDN1_0`, `DKRP1_0`, `DKUP1_0`, `DMWM1_0`) are
  accepted nowhere and every 1.x minor is negotiated down to the
  1.6 codec set. The demo speaks plain TCP; TLS is provided but
  needs certificates at the call site.

## Upstream gaps (Toto itself)

LAN bind, the X11 inject entry points, the UTF-8 codec, multicast
join, stdin byte reads (`read_bytes`, paired with `term_make_raw`
in `lib/console.gzv`), pointer/screen queries, the X11 clipboard
(INCR-aware both directions, 16 MiB cap), and the XInput2 capture
session (`x11_capture_start` / `next` / `stop`) all landed upstream
and are adopted above. Two gaps remain:

1. **No widget toolkit.** Server configuration stays the
   line-based `kontrol.conf` format (plus `host/ui.py`); dialogs
   and trays are host-side by design.
2. **Wayland capture is host-side by design.** Global
   capture/injection is forbidden to ordinary clients; it needs
   the InputCapture portal plus compositor-side pieces — a host
   daemon implementing the `PlatEvent`/`PlatCaps` contract.

## Mapping to the C++ tree

| C++ (`src/lib/…`) | Toto |
| ------------------ | ---- |
| `barrier/protocol_types.*`, `ProtocolUtil`, `PacketStreamFilter` | `lib/protocol.gzv` |
| `ClipboardChunk`, `FileChunk`, `StreamChunker` (framing half) | `lib/clipboard.gzv` |
| `server/Config.*`, `option_types.h` | `lib/config.gzv` |
| `server/ClientListener`, `client/ServerProxy`, keepalive/route core | `lib/session.gzv` |
| `platform/*`, `arch/*`, `gui/*` | `lib/platform.gzv` seam + pure-Toto X11 (`host/adapter` fallback) |
| *(new: pairing, v2 envelope, mDNS query, check-conf)* | `lib/pairing.gzv`, `lib/v2frame.gzv`, `lib/mdns.gzv`, `lib/doctor.gzv` |
| screen-edge sensing, clipboard, key/mouse polling (X11) | `lib/edge.gzv`, `lib/clipsync.gzv`, `lib/x11capture.gzv` |
