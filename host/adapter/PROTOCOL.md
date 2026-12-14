# Kontrol adapter frame protocol (v1)

The pure-Toto core never touches OS APIs. `kontrol-adapter` (a small
C program using X11/XTEST) owns capture and injection; it talks to
Toto over loopback TCP, default port **24801**.

## Framing

Every frame is `u32be length + body`, where length counts the body
bytes (kind byte included). Lengths above 1 MiB are protocol errors.

## Body: u8 kind + fields (all big-endian)

| Kind | Direction | Fields | Meaning |
| ---- | --------- | ------ | ------- |
| `H` | daemon → Toto | u32 version (`1`) | hello, sent on accept |
| `M` | both | u16 x, u16 y | absolute pointer position |
| `R` | both | i16 dx, i16 dy | relative motion |
| `B` | both | u8 button, u8 down (`0`/`1`) | buttons 1-3 |
| `K` | both | u16 code, u16 mask, u8 down | raw keycode + Barrier modifier mask + press flag |
| `W` | both | i16 dx, i16 dy | wheel ticks × 120 (right/down positive) |
| `E` | daemon → Toto | u32 length + bytes | ASCII error text, e.g. rejected inject |

Body lengths: `H` 5, `M` 5, `R` 5, `B` 3, `K` 6, `W` 5, `E` variable.

## Modifier mask (in `K` frames)

Bit 0 Shift, bit 1 Control, bit 2 Alt, bit 4 Super, bit 12 CapsLock —
the `KeyModifier*` values from Barrier's `key_types.h`. The daemon
maps X state (`ShiftMask`, `ControlMask`, `Mod1Mask`, `Mod4Mask`,
`LockMask`) onto these bits.

## Mapping to Barrier messages (Toto side)

- `M` → `DMMV`, `R` → `DMRM`, `W` → `DMWM`
- `B` down/up → `DMDN`/`DMUP`
- `K` down/up/repeat → `DKDN`/`DKUP`/`DKRP` (keycodes are platform
  raw codes; keysym translation is future work)

## Capture limits (poll mode)

The daemon samples pointer, buttons, and keymap every 20 ms:
motion and held buttons/keys are reliable, clicks shorter than the
sampling window can be missed, and wheel *capture* is not
implemented (wheel bits are momentary — that needs XInput2 events).
Wheel *injection* works. Missing X display or XTEST aborts with a
message on stderr and a nonzero exit; `--selftest` exercises the
framing path with no X at all.
