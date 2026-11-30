# Per-link playback notification tests

These programs verify the `op_set_link_change_callback()` feature.
They are standalone and not wired into the CMake/autotools build, so they do
not affect the library build.

## Inputs

`gen_chained.c` produces a chained Ogg Opus file with three links that differ
in both channel layout and tags:

| link | serial no. | channels | TITLE tag |
|------|-----------:|---------:|-----------|
| 0    | 1001       | 1 (mono) | ONE       |
| 1    | 2002       | 2 (stereo) | TWO     |
| 2    | 3003       | 1 (mono) | THREE     |

## Build and run

From this directory, with the library already built in `../build`:

```sh
PKGS="$(pkg-config --cflags --libs opus ogg)"

# Generate the chained input.
cc -std=c89 -pedantic -Wall -Wextra $PKGS -I../include \
  gen_chained.c -o gen_chained -lm
./gen_chained chained.opus

# Main verification (all read paths, seek semantics, deep-copy lifetime,
# bit-identical PCM with and without a callback).
cc -std=c89 -pedantic -Wall -Wextra $PKGS -I../include \
  test_link_notify.c -o test_link_notify ../build/libopusfile.a -lm
./test_link_notify chained.opus

# 16-bit-only API (also used for OP_FIXED_POINT / OP_DISABLE_FLOAT_API).
cc -std=c89 -pedantic -Wall -Wextra $PKGS -I../include \
  test_short.c -o test_short ../build/libopusfile.a -lm
./test_short chained.opus

# Runtime subscribe/unsubscribe/re-subscribe semantics.
cc -std=c89 -pedantic -Wall -Wextra $PKGS -I../include \
  test_toggle.c -o test_toggle ../build/libopusfile.a -lm
./test_toggle chained.opus
```

For an AddressSanitizer/UBSan run, add
`-g -fsanitize=address,undefined -fno-omit-frame-pointer` and set
`ASAN_OPTIONS=detect_leaks=1`.
