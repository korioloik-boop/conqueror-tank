# Binary UART link between the ESP32 and the UNO

The ESP32 and the UNO exchange [Bitproto](https://github.com/hit9/bitproto)
messages at the unchanged 9600 baud, 8N1 (#28). JSON ends at the ESP32: the
browser, `tankctl.py` (including `raw`), the proxy and the stock app on TCP
port 100 use the same commands and receive the same `{tag_ok}` replies as
before. Only a program that writes JSON **directly into the UNO's USB port**
no longer works, except for STOP.

**Upload both boards from the same version.** See
[mismatched boards](#mismatched-boards) for what happens otherwise.

## Messages

[`protocol/uart_link.bitproto`](../protocol/uart_link.bitproto) is the single
definition of all messages. `python tools/gen_protocol.py` generates the C
codec with the pinned bitproto 1.3.3 and copies it, together with
`protocol/uart_frame.h`, into both sketches. Never edit those copies; a test
fails if they are out of date.

| Bytes on the wire | JSON | Binary |
| --- | ---: | ---: |
| N122 drive with a one-letter tag | 34 | 10 |
| N120 both tracks | 49 | 10 |
| N123 camera direction | 25 | 7 |
| N121 keepalive with tag | 17 | 6 |
| N21 range query | 23 | 8 |
| `{t_ok}` reply | 6 | 7 |
| `{d_40}` range reply | 6 | 9 |
| STOP | 9 | 10 |

One byte takes about 1.04 ms. These are sizes, not measured latencies.

- **Frame:** `COBS(message, CRC-16/CCITT little-endian)` between two `0x00`
  delimiters. The first one keeps noise on the line from destroying the frame. A damaged frame is dropped as a whole and reception recovers at
  the next delimiter. The CRC detects transmission errors; it is no
  authentication.
- **First byte:** protocol version (3 bits) and operation (5 bits). This byte
  keeps its place in every future version.
- **Tags:** a message carries a one-byte id instead of the free-text `H`. The
  ESP32 keeps the last 32 tags and restores the text in the reply. The tags of
  the latest timed N2 and N7 sent to the UNO are kept until they are replaced, because their
  replies may come much later. The upper three bits number the N120/N122
  targets, so that a reply confirms one of them and not another. See
  [lost frames](command-dispatch.md#policy-and-scheduling).
- **Ranges:** the ESP32 checks values before encoding, since the generated
  encoder silently cuts bits. Loosely checked stock fields keep their old
  meaning: missing or out of range is 0. Text or `true` in a numeric field is
  now `invalid`. JSON has one number type, so `1.0` equals `1` everywhere,
  including `G`.

## STOP is still text

Global STOP is sent as the text `{"N":100}` plus the delimiter. Every UNO
firmware since the stock one understands it. The UNO looks for `"N":100` and
`"N":110` in all received bytes, independently of framing, so the STOP of a
former ESP32 firmware is honoured as well.

## Mismatched boards

| | Former UNO, new ESP32 | New UNO, former ESP32 |
| --- | --- | --- |
| Drive, camera, lights | Not executed; the ESP32 answers `uno_firmware` | Not executed; the UNO answers `{pilot_busy}` |
| STOP | Works | Works |
| Mode started with the button | STOP ends it | STOP ends it |
| What the cockpit shows | Permanent red warning | "Command rejected" |

When the UNO is silent for a second, the ESP32 asks for its protocol version,
alternating with a harmless old JSON question (N23) until it is known to
match. No answer for five seconds shows "The UNO does not answer"; commands
are still sent then, because only the return wire may be broken. `GET /dispatch`
reports `uno_firmware`: `unknown`, `matched`, `old_firmware`, `other_version`
or `no_reply`.

To roll back, upload both boards from the older version.

## Changing the protocol

1. Edit the `.bitproto` file and raise `PROTOCOL_VERSION` for any change of an
   existing layout or number.
2. Run `python tools/gen_protocol.py` and commit the generated files.
3. Adapt `esp32-cam-sta/uno_link.h` and `HandleMessage` in the UNO sketch.

## Verification

- `tests/uno_link.cpp` runs the encoder of the ESP32 against the receiver of
  the UNO: every command, value limits, every single-bit error and every lost
  byte of sample frames, tags, and the firmware check.
- The simulator tests send the same JSON scenarios as before through the
  ESP32 encoder into the compiled UNO firmware and check the restored text.
- `tools/test_uno_mismatch_simavr.sh` covers a new UNO with a former ESP32.
  With a UNO ELF from before this change and `--former` it covers the reverse.

Nothing here was measured on the robot.
