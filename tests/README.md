# Decode-callback takeover unit tests

This directory contains unit tests for the packet-takeover chain exposed by
`op_set_decode_callback()` and for the three documented gain responsibilities
(header gain, R128 tag gain, application gain offset).

The suite is **test-only code**. It does not modify the library or its build;
it consumes the library exclusively through the public API declared in
`include/opusfile.h` and links the already-built `libopusfile`.

## What is asserted, and from which contract

Everything the tests check is derived from the documented public behavior,
never from internal numeric paths:

- `op_decode_cb_func` returns `0` after writing exactly
  `_nsamples*_nchannels` samples, `OP_DEC_USE_DEFAULT` to defer to the
  library, or a libopus error code on failure; the requested sample format is
  exactly `OP_DEC_FORMAT_FLOAT` or `OP_DEC_FORMAT_SHORT`.
- `op_read()` / `op_read_float()` return samples-per-channel on success, `0`
  at EOF, and `OP_EBADPACKET` when a packet cannot be decoded — regardless of
  whether the failure came from the application callback or from the
  library's own decoder.
- The gain formula published in the `OpusHead.output_gain` documentation:
  linear scale `pow(10, gain_q8 / (20*256))`, with `OP_HEADER_GAIN`,
  `OP_ALBUM_GAIN`, `OP_TRACK_GAIN`, and `OP_ABSOLUTE_GAIN` selecting what the
  `op_set_gain_offset()` value is relative to, and the total clamped to
  `[-32768,32767]/256 dB`.

### Test layout

| File | Responsibility |
| --- | --- |
| `opf_test_fixtures.[ch]` | Synthesizes in-memory Ogg Opus streams at runtime using the public libogg muxing and libopus multistream encoder APIs. The source signal is a deterministic sine wave, so level predictions are independent of library internals. |
| `opf_test_callbacks.[ch]` | Application-side callbacks that take every packet, no packet, or alternating packets, plus variants that propagate a libopus error, return an illegal positive status, or bypass the decoder gain. |
| `opf_test_harness.[ch]` | Dependency-free assertion/registration harness with per-test failure isolation. |
| `test_decode_callback.c` | Interleaved takeover vs. default handling: identical format and sample content in float and 16-bit, small-buffer path, EOF, link index, and the `OP_EBADPACKET` error-meaning equivalence for both read APIs. |
| `test_gain_responsibilities.c` | Header / R128 track / R128 album / application-offset responsibilities, float vs. short loudness explained by the published formula, clipping and float→short conversion, total-gain clamping, and a demonstration that bypassing the configured decoder gain breaks the predicted level. |

The takeover and default paths are always decoded from separate
`OggOpusFile` handles and compared against each other and against the
external acoustic prediction, so "the two paths happen to share an internal
computation" is never treated as correctness.

## Building and running

The static library must already be built (the repository's CMake/Ninja build
produces `../build/libopusfile.a`).

### Plain shell / make

```sh
./build_tests.sh
./build_tests/opf_tests            # run all tests
./build_tests/opf_tests gain      # run only tests whose name contains "gain"
```

Override paths through environment variables if needed:

```sh
CC=clang OPF_LIB=/path/libopusfile.a OPUS_INCLUDE=/path/opus \
  ./build_tests.sh
```

### CMake / CTest (standalone, does not touch the library build)

```sh
cmake -S . -B build-cmake
cmake --build build-cmake
ctest --test-dir build-cmake --output-on-failure
```

### Sanitizers

```sh
cc -std=c99 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I ../include -I /usr/include/opus -I . \
  opf_test_harness.c opf_test_fixtures.c opf_test_callbacks.c \
  test_decode_callback.c test_gain_responsibilities.c \
  ../build/libopusfile.a -logg -lopus -lm -o /tmp/opf_tests_asan
/tmp/opf_tests_asan
```

## Notes on determinism

- 16-bit comparisons disable dithering via the public
  `op_set_dither_enabled(of, 0)` switch so quantization is deterministic.
- Fixtures use CBR and a fixed serial number / pre-skip, making every run
  byte-reproducible.
- Gain "steps" use Q8 values (`1541` ≈ 6.02 dB) and always compute the
  expected linear factor with the same `pow(10, ...)` formula the header
  documents, instead of hard-coding exact factors of two.
