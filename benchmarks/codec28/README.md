# UART serialization research (issue #28, phase 1 only)

**Decision requested from the owner, not a protocol implementation.** This entire
directory is a standalone data serialization experiment. It does not import the
robot application, dispatch commands, talk to a serial port, flash a board or
alter the production firmware/JSON interface. Base reviewed:
`24b042ba9a23c6e068fb4c5e01e74a0f9e58441f` (main after PR #26).
The scheduler/backpressure and state-isolation work is separate (#27).
Compatibility validation and the previously identified contract deficiencies
remain in #1; no new malformed-input or fault-injection workload is introduced.

## Recommendation

Either compact format is a large improvement on this 8-bit CPU. Choose
**Bitproto generated optimized C** if the schema will be shared between
the ESP32 and host tools: it gives a version-controlled declarative schema and
avoids maintaining two manually synchronized encoders. It also packs the narrow
fields in the four-value shape one byte smaller than a plain byte layout.
Choose the **handwritten explicit fixed-byte layout** if the schema is small,
stable and maintainers prefer the absolute minimum code/dependency overhead:
it was 352 bytes smaller in the standalone image and slightly faster on AVR.
Its codec must not be a raw native struct copy.

Do not choose solely by a microsecond difference between these two. With
9600 bit/s UART, a single additional byte takes ~1.04 ms, much longer than the
entire simulated binary codec call. First agree the flat field/range and response
contract, then complete #27's ordered/bounded dispatch and verify the full paired
firmware. A higher baud (#29) complements rather than replaces this work. Neither
binary protocol nor 38400 baud is selected or enabled by this PR.

## Evidence: actual AVR code generation and offline timing

The test uses the repository's exact vendored **ArduinoJson 6.11.1** header
(`StaticJsonDocument<200>` and mutable, zero-copy input on AVR), **Bitproto
1.3.3** C output (`-O --endian little`) and a small explicit byte layout.
No dynamic allocation is required by these codec implementations. All use
the same numerical fixtures, shaped like the existing flat records; no
device command is dispatched. The baseline for a numeric reply is the
existing tagged-text style, not JSON. Its encode/decode here is a small
standalone decimal formatter/parser, not a measurement of Arduino Serial
printing.

Toolchain: real Arduino AVR 1.8.6 GCC 7.3.0-atmel3.6.1-arduino7, target
ATmega328P; `-Os -flto -mcall-prologues -Wl,--relax` and section GC.
The isolated ELF has no Arduino core, I2C, Servo, timers or hardware UART.
We run it on **simavr 1.6** at a modelled 16 MHz, observe instruction cycle
counts and the actual AVR stack pointer when an operation is marked active,
and verify each round trip. 2,048 iterations of each of six shapes =
12,288 round trips **per codec**, on both AVR model and native x86-64.
The rolling encoded-byte digest matches per codec across the two
architectures. The [longer repetition](results/long-run/) exercised 10,000
round trips per shape (60,000 per codec) on both host and AVR, again with
matching digests, unchanged peak stack depths and zero heap calls. The
ordinary standalone AVR program contains no linked
malloc/calloc/realloc/free symbols; allocation-wrapper counter remains zero
in every run. Matching digests are a cross-platform regression check, not
a formal proof or a wire integrity check.

All measured numbers below are from [the saved run](results/). Flash is
`text + data`; static SRAM is `data + bss`. These include the shared harness,
both data buffers, and wrapper code, not the incremental size within the
existing firmware. In particular JSON has two 96-byte buffers in the harness,
whereas each binary path has two 12-byte buffers. The **whole** real UNO build
currently has other stack/heap needs, including Arduino `String` for response
tags. No claim is made that those allocations or leaks have been eliminated
or that these differences equal bytes recovered from the real firmware.

| Standalone target | Flash B | Static SRAM B | Peak active stack B | Max additional stack during decode B | Heap calls |
|---|---:|---:|---:|---:|---:|
| ArduinoJson | 8,430 | 334 | 503 | 437 | 0 |
| Bitproto | 1,672 | 42 | 80 | 14 | 0 |
| Fixed layout | 1,320 | 48 | 68 | 2 | 0 |

For reference, the stack observer measures the minimum SP while the codec
phase is active. Total active stack is RAMEND minus minimum SP (includes
common harness locals); the additional figure uses SP at phase entry.
There are no competing interrupts, ISR stack usage or stacks of other
firmware modules in this model.

**Mean encode / decode microseconds at simulated 16 MHz** (cycles divided
by 16, not hardware wall-clock and not end-to-end command latency):

| Shape | JSON / tagged text | Bitproto | Fixed layout |
|---|---:|---:|---:|
| Header | 299.9 / 247.9 | 4.3 / 4.4 | 1.9 / 2.6 |
| Scalar | 385.3 / 353.2 | 4.8 / 4.9 | 2.3 / 3.2 |
| Pair incl. signed 16-bit field | 532.4 / 473.2 | 5.0 / 5.6 | 2.9 / 3.6 |
| Quad incl. two 2-bit fields | 946.5 / 747.2 | 6.8 / 6.8 | 3.5 / 4.3 |
| Four values + uint32 duration | 1,421.8 / 947.2 | 6.6 / 7.9 | 4.6 / 5.3 |
| Numeric tagged reading | 49.8 / 22.4 | 5.1 / 5.1 | 1.9 / 2.8 |

A timed operation includes the corresponding bounded buffer's serialization,
field extraction/assignment and function call, not fixture setup, input copy,
verification, digest update, transport checksum or framing. The model
measures the encoder too, even though UNO normally parses commands and replies
using text, not ArduinoJson encoding. The desktop timings in the raw results
contain two clock reads per call; they are sensitive to host timer resolution,
CPU scheduling, and clock-read overhead. Prefer the actual AVR instruction
counts for this decision. The tested repetition count is finite, not
hours of continuous firmware operation. Retest memory high-water and real
allocator behavior after integration using #35's diagnostics.

## Source and compatibility inventory

The public client protocol remains flat JSON (`H` optional string tag,
`N` integer selector, `D1..D4` numeric fields, `T` optional duration where
applicable). The UNO accumulates at most 95 characters before NUL in a
96-byte static buffer, and the ESP32 currently bounds incoming text to 95
bytes. Current code has partially enforced ranges; this is an inventory of
intended ordinary values and implemented storage, **not an assertion that
all validation is complete**.

Source: [UNO command switch, lines 1635–1939](https://github.com/korioloik-boop/conqueror-tank/blob/24b042ba9a23c6e068fb4c5e01e74a0f9e58441f/ConquerorCar_Driver_20220311/ApplicationFunctionSet_xxx0.cpp#L1635-L1939),
[UNO field declarations](https://github.com/korioloik-boop/conqueror-tank/blob/24b042ba9a23c6e068fb4c5e01e74a0f9e58441f/ConquerorCar_Driver_20220311/ApplicationFunctionSet_xxx0.h#L93-L116),
[ESP UART input/lease](https://github.com/korioloik-boop/conqueror-tank/blob/24b042ba9a23c6e068fb4c5e01e74a0f9e58441f/esp32-cam-sta/serial_mux.cpp),
[CLI](https://github.com/korioloik-boop/conqueror-tank/blob/24b042ba9a23c6e068fb4c5e01e74a0f9e58441f/tankctl.py#L20-L26).

| N | Flat fields after tag/type | Nominal ordinary values / response behavior |
|---|---|---|
| 1 | D1, D2, D3 (uint8 storage) | selector 0–2, PWM 0–255, direction 0–2; tagged ok |
| 2, 3 | D1, D2 (uint8); T (uint32, N2 only) | directional selector 1–4, PWM 0–255; N2 timed completion, N3 tagged ok |
| 4 | D1, D2 (uint8) | paired PWM values 0–255; tagged ok |
| 5 | D1, D2 | axis selector 1–3; signed UNO int accepted then mount clamp; tagged ok |
| 7, 8 | D1–D4 (uint8); T (uint32, N7 only) | LED selector and color channels; timed completion or tagged ok |
| 21 | D1 (numeric) | 1 status/boolean, 2 distance reading |
| 22 | D1 (numeric) | 0–2 selects line-sensor reading; tagged integer |
| 23 | none | tagged boolean |
| 100, 110 | none | clear/stop or programming mode; raw ok or tagged ok |
| 101 | D1 | legacy mode selector 1–3, raw ok |
| 102 | D1 | legacy rocker selector 1–9, no regular ack |
| 105 | D1 | brightness step selector 1–2, no regular ack |
| 106 | D1 | camera nudge selector 1–5, no regular ack |
| 120 | D1–D4 | two uint8 PWM values, two direction values 0–2, tagged ok except terminal stop path |
| 121 | none | lease refresh, no ack |

Preserve optional fields/default values, full timing width, signed values or
their already-defined clamping semantics, channel mapping, tagged numeric
and boolean replies, tagged/bare acknowledgements, completion replies, and
non-reply behavior. Legacy connectivity text `{Heartbeat}` is not a JSON
object or a new movement request; its handling stays at the relevant boundary.
The ESP32 currently sends an untagged shorter internal header on some paths.

The benchmark deliberately restricts a tag to **one ASCII byte** (the common
deck/CLI tags are one byte). This is **not** a proposed new restriction to the
public API. Arbitrary supported public `H` strings require a defined bounded
mapping/correlation strategy at the ESP32, or a separately sized tag field.
Concurrent outstanding/deferred responses, reset/reconnect handling and exact
legacy response reconstruction must be covered by #1/#27 and approved before
adopting a binary layout. The sample narrow fields illustrate packing savings
only; a final schema must enforce the agreed ranges before packing. No fixed
width field should silently truncate values outside them.

## Separate serialization from framing

Bitproto itself provides encode/decode over a caller-provided byte buffer.
It does not delimit a UART stream, specify a checksum, authenticate a peer,
validate this application's ranges or define transport scheduling. So does
the handwritten codec. For cost estimation only, both considered binary
representations include the **same 6-byte framing allowance** for short
records: one version/type byte, one payload-length byte, two CRC-16 bytes,
one COBS overhead byte and one frame delimiter. This covers the <254-byte
examples, not an unrestricted frame length. COBS is one possible unambiguous
framing; an alternative must preserve bounded complete-frame recognition.
Choose exact header/version/type allocation, integrity parameters and
correlation scheme during phase 2. Integrity is for transmission errors, not
authentication or authorization.

A complete implementation should recognize complete bounded frames, verify
length/version/type/integrity before accepting a new record, separate
diagnostics (unknown version, truncated input, length/integrity error and
successful frames), and resynchronize to the next valid frame boundary. It
must not replay old commands after recovery or interpret arbitrary bytes
as a valid action. Queue and STOP/lease behavior remain the responsibility
of the agreed #27 dispatcher, not the serializer. No framing implementation,
fault simulation, new driver behavior or production protocol exists in this PR.

The [wire accounting script](wire_sizes.py) uses ordinary example lengths
and compares old text with framed binary at 8N1 (10 bits per byte); numbers
are theoretical minimum serialization-on-wire only, excluding all queues,
software and clock errors. Existing JSON has braces but no separate CRC.
A hypothetical equal-integrity framed JSON path would also pay the six
additional bytes. The following compact examples are representative, not
guaranteed sizes for every possible tag/value:

| Example | Existing text B | Bitproto framed B | Fixed framed B | Text / BP / fixed at 9600 ms | Text / BP / fixed at 38400 ms |
|---|---:|---:|---:|---:|---:|
| Tagged header | 17 | 8 | 8 | 17.71 / 8.33 / 8.33 | 4.43 / 2.08 / 2.08 |
| Untagged internal header | 9 | 8 | 8 | 9.38 / 8.33 / 8.33 | 2.34 / 2.08 / 2.08 |
| Scalar query | 23 | 9 | 9 | 23.96 / 9.38 / 9.38 | 5.99 / 2.34 / 2.34 |
| Two numeric fields | 31 | 11 | 11 | 32.29 / 11.46 / 11.46 | 8.07 / 2.86 / 2.86 |
| Four narrow-field values | 49 | 11 | 12 | 51.04 / 11.46 / 12.50 | 12.76 / 2.86 / 3.13 |
| Tagged numeric reading | 7 | 9 | 9 | 7.29 / 9.38 / 9.38 | 1.82 / 2.34 / 2.34 |

Short current messages may not get much smaller or can even grow once
integrity/framing is counted. See [all rows including timed and ack](results/wire_sizes.csv).
An internal 16-bit correlation identifier would add one more byte versus
the sample tag; the exact public-tag mapping is still undecided. 38400 is
a **candidate**, not a physically tested baud rate.

## Generator, licenses and portability

Bitproto `1.3.3` is pinned to official
[release tag v1.3.3](https://github.com/hit9/bitproto/tree/v1.3.3),
commit `ec51a5bee47532e793777cdefa9236502cd0c4e5`.
It is **BSD-3-Clause**, not MIT; notice included alongside generated code.
The official [compiler docs](https://bitproto.readthedocs.io/en/latest/compiler.html),
[optimization guide](https://bitproto.readthedocs.io/en/latest/performance.html)
and [endianness guide](https://bitproto.readthedocs.io/en/latest/endianness.html)
explain its generated fixed-width bit layout. The optimized mode emits
standalone C routines from the schema (no separate linked Bitproto runtime);
the normal mode uses its C runtime and was not benchmarked here. The exact
optimized C output compiled unchanged with the pinned AVR GCC plus native
C/C++. The same header has C++ linkage guards. It is generated for
little-endian targets; the ESP32 board builds also use little-endian Xtensa
targets so this approach is reasonable to integrate, **but this PR does
not compile a new ESP32 codec integration**. The tested compiler lists
C, Go and Python; there is no JavaScript generator in 1.3.3. None is needed
for the existing browser API. Upstream code and generated source
[license](https://github.com/hit9/bitproto/blob/v1.3.3/license-bsd3.rst).
ArduinoJson is MIT; this benchmark includes the already vendored header
rather than adding another copy. Official
[StaticJsonDocument](https://arduinojson.org/v6/api/staticjsondocument/)
and [deserialization](https://arduinojson.org/v6/api/json/deserializejson/)
docs describe in-place storage/mutable zero-copy input.

## Reproduce

From repository root, no hardware:

```sh
# Native C/C++ compilers on PATH, default 30k repetitions per shape
python benchmarks/codec28/run.py
# Windows may use the available clang/clang++ via CC, CXX environment variables.
# Linux with installed AVR 1.8.6 toolchain and libsimavr-dev:
python benchmarks/codec28/run.py \
  --avr-bin /path/to/avr-gcc/7.3.0-atmel3.6.1-arduino7/bin \
  --simavr-include /usr/include --simavr-lib /usr/lib/x86_64-linux-gnu \
  --output /tmp/codec28-results
python benchmarks/codec28/wire_sizes.py
```

The optional AVR runner is Linux-oriented (libsimavr), compiles actual AVR
instructions, and executes the synthetic ELF only. It stops on the explicit
completion marker, never opens a serial port. Adjust `--rounds` for longer
finite repeated tests; never use these numbers as hardware latency
measurements. The native run with AVR option uses an equal count to verify
encoded-byte digests. Normal Windows-only CI is unchanged.

Regenerate the checked-in C files only using pinned generator:

```sh
python -m pip install bitproto==1.3.3
bitproto c benchmarks/codec28/records.bitproto benchmarks/codec28/generated -O --endian little -q
```

No production source consumes these files. Phase 2 needs owner approval,
a complete flat compatibility suite, actual paired S3/WROVER/UNO builds,
and real physical validation of the chosen link parameters. Continue to
use the current working JSON path until that decision.
