/********************************************************************
 *                                                                  *
 * THIS FILE IS PART OF THE libopusfile SOFTWARE CODEC SOURCE CODE. *
 * USE, DISTRIBUTION AND REDISTRIBUTION OF THIS LIBRARY SOURCE IS   *
 * GOVERNED BY A BSD-STYLE SOURCE LICENSE INCLUDED WITH THIS SOURCE *
 * IN 'COPYING'. PLEASE READ THESE TERMS BEFORE DISTRIBUTING.       *
 *                                                                  *
 * THE libopusfile SOURCE CODE IS (C) COPYRIGHT 1994-2026           *
 * by the Xiph.Org Foundation and contributors https://xiph.org/    *
 *                                                                  *
 ********************************************************************

 function: unit tests for chained Ogg Opus playback
 last mod: $Id$

 ********************************************************************/

/*These tests verify the "valid playback sample" contract for chained Ogg
   Opus streams: each link contributes exactly the samples delimited by its
   own pre-skip and end-trimming, and the decoder must deliver those samples
   to the player in their original order, exactly once, at consecutive
   whole-file PCM positions.
  Specifically, the tests here check that
   - op_pcm_total() reports, for each link and for the whole chain, exactly
     the number of samples left after applying that link's pre-skip and
     end-trim,
   - decoding (with a deliberately small buffer, so decode buffering and
     logical-link switching interact) yields exactly those samples, in link
     order, with op_pcm_tell() advancing in lockstep, never repeating a
     sample and never resurrecting trimmed ones,
   - every buffer returned by op_read() carries the channel count of the
     logical link it belongs to,
   - the sample content itself proves the trimmed head/tail regions (marked
     with a loud signal in the encoded stream) are not returned, and
   - end-of-file is reported precisely once all valid audio has been
     delivered.

  The chained test file is synthesized in memory with libopus and libogg,
   so the tests are fully self-contained.*/

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <opus.h>

#include "opusfile.h"

#if !defined(M_PI)
# define M_PI 3.14159265358979323846
#endif
#if !defined(OP_MIN)
# define OP_MIN(_a, _b) ((_a) < (_b) ? (_a) : (_b))
#endif

/* ------------------------------------------------------------------ */
/* Minimal test harness.                                               */

static int nchecks;
static int nfailures;

#define CHECK(_cond) do { \
    nchecks++; \
    if (!(_cond)) { \
      nfailures++; \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #_cond); \
    } \
  } while (0)

#define CHECK_I64(_a, _b) do { \
    ogg_int64_t a_ = (ogg_int64_t)(_a); \
    ogg_int64_t b_ = (ogg_int64_t)(_b); \
    nchecks++; \
    if (a_ != b_) { \
      nfailures++; \
      fprintf(stderr, "FAIL %s:%d: %s (%lld) != %s (%lld)\n", \
       __FILE__, __LINE__, #_a, (long long)a_, #_b, (long long)b_); \
    } \
  } while (0)

/* ------------------------------------------------------------------ */
/* Growable byte buffer used to assemble the chained file.             */

typedef struct {
  unsigned char *data;
  size_t         len;
  size_t         cap;
} Buf;

static void buf_append(Buf *_b, const void *_p, size_t _n) {
  if (_b->len + _n > _b->cap) {
    size_t cap = _b->cap ? _b->cap : 4096;
    while (cap < _b->len + _n) cap <<= 1;
    _b->data = (unsigned char *)realloc(_b->data, cap);
    if (_b->data == NULL) {
      fprintf(stderr, "out of memory\n");
      exit(2);
    }
    _b->cap = cap;
  }
  memcpy(_b->data + _b->len, _p, _n);
  _b->len += _n;
}

/* ------------------------------------------------------------------ */
/* Link specification and in-memory encoder/muxer.                     */

#define FRAME_SIZE 960 /* 20 ms frames at 48 kHz */
#define SAMPLE_RATE 48000
#define AMP_SCALE 28000.0
/* Loud marker placed in the encoded (but trimmed) head/tail regions. */
#define MARKER_AMP 0.9
/* Valid-region amplitude ramps from AMP_LO to AMP_HI. */
#define AMP_LO 0.1
#define AMP_HI 0.5

typedef struct {
  opus_uint32 serial;
  int         channels;
  double      freq;
  int         n_frames;      /* 20 ms frames fed to the encoder */
  int         extra_preskip; /* leading samples trimmed via pre-skip,
                                on top of the encoder lookahead */
  int         end_trim;      /* trailing samples trimmed via the final
                                granule position */
  /* Filled in by build_link(): */
  int         preskip;       /* total pre-skip written to OpusHead */
  ogg_int64_t decoded;       /* total samples the decoder will produce */
  ogg_int64_t valid;         /* expected playable samples */
} LinkSpec;

/*The input signal for sample i of channel ch: a loud constant-amplitude
   marker in the regions that pre-skip/end-trim will remove, and a quieter
   ramping sine inside the valid region, so decoded output can be checked
   against the trimming contract.*/
static double link_signal(const LinkSpec *_s, ogg_int64_t _i, int _ch,
 int _lookahead) {
  ogg_int64_t valid_beg;
  ogg_int64_t valid_end;
  double      amp;
  valid_beg = _s->extra_preskip;
  valid_end = _s->decoded - _s->end_trim - _lookahead;
  if (_i < valid_beg || _i >= valid_end) amp = MARKER_AMP;
  else {
    double t = (double)(_i - valid_beg) / (double)(valid_end - valid_beg - 1);
    amp = AMP_LO + (AMP_HI - AMP_LO) * t;
  }
  return amp * sin(2.0 * M_PI * _s->freq * (double)_i / SAMPLE_RATE
   + _ch * 0.8);
}

static void write_le16(unsigned char *_p, unsigned _v) {
  _p[0] = (unsigned char)(_v & 0xFF);
  _p[1] = (unsigned char)(_v >> 8 & 0xFF);
}

static void write_le32(unsigned char *_p, opus_uint32 _v) {
  _p[0] = (unsigned char)(_v & 0xFF);
  _p[1] = (unsigned char)(_v >> 8 & 0xFF);
  _p[2] = (unsigned char)(_v >> 16 & 0xFF);
  _p[3] = (unsigned char)(_v >> 24 & 0xFF);
}

/*Encode one link per _spec and append its Ogg pages to _out.
  Returns 0 on success.*/
static int build_link(Buf *_out, LinkSpec *_spec) {
  ogg_stream_state  os;
  ogg_packet        pkt;
  ogg_page          og;
  OpusEncoder      *enc;
  opus_int16       *pcm;
  unsigned char    *packet;
  unsigned char     head[19];
  unsigned char     tags[16];
  ogg_int64_t       nsamples;
  ogg_int64_t       i;
  int               lookahead;
  int               nframes;
  int               err;
  int               f;
  int               ret;

  nframes = _spec->n_frames;
  nsamples = (ogg_int64_t)nframes * FRAME_SIZE;
  _spec->decoded = nsamples;

  enc = opus_encoder_create(SAMPLE_RATE, _spec->channels,
   OPUS_APPLICATION_AUDIO, &err);
  if (err != OPUS_OK || enc == NULL) return -1;
  opus_encoder_ctl(enc, OPUS_GET_LOOKAHEAD(&lookahead));
  opus_encoder_ctl(enc, OPUS_SET_BITRATE(_spec->channels == 1 ? 96000 : 128000));
  _spec->preskip = lookahead + _spec->extra_preskip;
  /*The link's valid length is what remains of the decoded samples after
     discarding pre-skip at the head and end-trim at the tail.*/
  _spec->valid = nsamples - _spec->preskip - _spec->end_trim;
  if (_spec->valid <= 0 || _spec->preskip > 65535) {
    opus_encoder_destroy(enc);
    return -1;
  }

  if (ogg_stream_init(&os, (int)_spec->serial) != 0) {
    opus_encoder_destroy(enc);
    return -1;
  }

  /*OpusHead.*/
  memset(head, 0, sizeof(head));
  memcpy(head, "OpusHead", 8);
  head[8] = 1;                          /* version */
  head[9] = (unsigned char)_spec->channels;
  write_le16(head + 10, (unsigned)_spec->preskip);
  write_le32(head + 12, SAMPLE_RATE);   /* informational input rate */
  write_le16(head + 16, 0);             /* output gain */
  head[18] = 0;                         /* channel mapping family 0 */
  memset(&pkt, 0, sizeof(pkt));
  pkt.packet = head;
  pkt.bytes = sizeof(head);
  pkt.b_o_s = 1;
  pkt.granulepos = 0;
  pkt.packetno = 0;
  ogg_stream_packetin(&os, &pkt);

  /*Minimal OpusTags (empty vendor string, no comments).*/
  memset(tags, 0, sizeof(tags));
  memcpy(tags, "OpusTags", 8);
  pkt.packet = tags;
  pkt.bytes = sizeof(tags);
  pkt.b_o_s = 0;
  pkt.granulepos = 0;
  pkt.packetno = 1;
  ogg_stream_packetin(&os, &pkt);
  while (ogg_stream_flush(&os, &og)) {
    buf_append(_out, og.header, (size_t)og.header_len);
    buf_append(_out, og.body, (size_t)og.body_len);
  }

  /*Generate the input signal, including the loud markers in the regions
     that will be trimmed away.*/
  pcm = (opus_int16 *)malloc(sizeof(*pcm) * (size_t)nsamples
   * (size_t)_spec->channels);
  packet = (unsigned char *)malloc(4096);
  if (pcm == NULL || packet == NULL) return -1;
  for (i = 0; i < nsamples; i++) {
    int ch;
    for (ch = 0; ch < _spec->channels; ch++) {
      double v;
      long  iv;
      v = link_signal(_spec, i, ch, lookahead) * AMP_SCALE;
      iv = lrint(v);
      if (iv > 32767) iv = 32767;
      if (iv < -32767) iv = -32767;
      pcm[i * _spec->channels + ch] = (opus_int16)iv;
    }
  }

  /*Encode and mux. The last 3 packets are forced onto their own final page
     so that end-trimming larger than a single packet is well-defined.*/
  ret = -1;
  for (f = 0; f < nframes; f++) {
    int nb;
    nb = opus_encode(enc, pcm + (size_t)f * FRAME_SIZE * _spec->channels,
     FRAME_SIZE, packet, 4096);
    if (nb < 0) goto out;
    if (f == nframes - 3) {
      /*Close the current page so the final page holds exactly the last 3
         packets (2880 samples > any end_trim used here).*/
      while (ogg_stream_flush(&os, &og)) {
        buf_append(_out, og.header, (size_t)og.header_len);
        buf_append(_out, og.body, (size_t)og.body_len);
      }
    }
    memset(&pkt, 0, sizeof(pkt));
    pkt.packet = packet;
    pkt.bytes = nb;
    /*Granule positions count decoded samples from the start of the link
       (including the pre-skip samples).*/
    pkt.granulepos = (ogg_int64_t)(f + 1) * FRAME_SIZE;
    if (f == nframes - 1) {
      /*Reducing the final granule position trims samples off the tail.*/
      pkt.granulepos = nsamples - _spec->end_trim;
      pkt.e_o_s = 1;
    }
    pkt.packetno = 2 + f;
    ogg_stream_packetin(&os, &pkt);
    while (ogg_stream_pageout(&os, &og)) {
      buf_append(_out, og.header, (size_t)og.header_len);
      buf_append(_out, og.body, (size_t)og.body_len);
    }
  }
  while (ogg_stream_flush(&os, &og)) {
    buf_append(_out, og.header, (size_t)og.header_len);
    buf_append(_out, og.body, (size_t)og.body_len);
  }
  ret = 0;
out:
  free(pcm);
  free(packet);
  ogg_stream_clear(&os);
  opus_encoder_destroy(enc);
  return ret;
}

/* ------------------------------------------------------------------ */
/* Shared fixture: a 3-link chained stream.                            */

#define NLINKS 3

static LinkSpec specs[NLINKS] = {
  /* serial, channels, freq, n_frames, extra_preskip, end_trim */
  { 1001, 1,  440.0, 50, 9600,  400, 0, 0, 0 },
  { 2002, 2, 1000.0, 40,    0,    0, 0, 0, 0 },
  { 3003, 1,  300.0, 25, 4800, 1500, 0, 0, 0 }
};

static Buf chained;
static ogg_int64_t total_valid;

static int build_fixture(void) {
  int li;
  memset(&chained, 0, sizeof(chained));
  total_valid = 0;
  for (li = 0; li < NLINKS; li++) {
    if (build_link(&chained, &specs[li]) != 0) return -1;
    total_valid += specs[li].valid;
  }
  return 0;
}

/* ------------------------------------------------------------------ */
/* Test 1: stream/link metadata must reflect each link's own trimming. */

static void test_info(void) {
  OggOpusFile *of;
  ogg_int64_t  cum;
  int          err;
  int          li;

  of = op_open_memory(chained.data, chained.len, &err);
  CHECK(of != NULL);
  if (of == NULL) return;

  CHECK(op_seekable(of));
  CHECK_I64(op_link_count(of), NLINKS);
  CHECK_I64(op_pcm_tell(of), 0);
  CHECK_I64(op_current_link(of), 0);

  cum = 0;
  for (li = 0; li < NLINKS; li++) {
    const OpusHead *head;
    CHECK_I64(op_serialno(of, li), specs[li].serial);
    CHECK_I64(op_channel_count(of, li), specs[li].channels);
    head = op_head(of, li);
    CHECK(head != NULL);
    CHECK_I64(head->channel_count, specs[li].channels);
    /*Each link keeps its own pre-skip...*/
    CHECK_I64(head->pre_skip, (ogg_int64_t)specs[li].preskip);
    /*...and its own valid length: decoded samples minus pre-skip and
       end-trim.*/
    CHECK_I64(op_pcm_total(of, li), specs[li].valid);
    cum += specs[li].valid;
  }
  /*The whole-file length is exactly the sum of the per-link valid
     lengths: nothing more (trimmed samples are not counted) and nothing
     less.*/
  CHECK_I64(op_pcm_total(of, -1), cum);
  CHECK_I64(op_pcm_total(of, -1), total_valid);
  /*A link index past the end of the chain is an error, not a clamped
     length.*/
  CHECK_I64(op_pcm_total(of, NLINKS), OP_EINVAL);

  op_free(of);
}

/* ------------------------------------------------------------------ */
/* Decode the whole chain with a small buffer, verifying per-link       */
/* counts, positions, channel counts and (optionally) collecting        */
/* channel-0 samples for content analysis.                              */

/*Small on purpose: forces decode buffering and link switching to
   interact many times per link.*/
#define READ_BUF_VALUES 512

static ogg_int64_t decode_all(OggOpusFile *_of, ogg_int64_t *_link_counts,
 opus_int16 **_collected, int _check_positions) {
  opus_int16  buf[READ_BUF_VALUES];
  ogg_int64_t cumulative;
  ogg_int64_t collected_total;
  int         prev_li;
  int         eof_reads;
  int         li;

  cumulative = 0;
  collected_total = 0;
  prev_li = -1;
  eof_reads = 0;
  for (li = 0; li < NLINKS; li++) _link_counts[li] = 0;

  for (;;) {
    int ret;
    int out_li;
    out_li = -1;
    ret = op_read(_of, buf, READ_BUF_VALUES, &out_li);
    CHECK(ret >= 0);
    if (ret < 0) break;
    if (ret == 0) {
      /*End of file: may only happen once every valid sample has been
         delivered, and must keep being reported on further reads.*/
      CHECK_I64(cumulative, total_valid);
      eof_reads++;
      if (eof_reads >= 2) break;
      continue;
    }
    CHECK(out_li >= 0 && out_li < NLINKS);
    if (out_li < 0 || out_li >= NLINKS) break;
    /*Links are delivered in order, never backwards.*/
    CHECK(out_li >= prev_li);
    prev_li = out_li;
    /*The data in this buffer belongs to the link reported via _li, and
       carries that link's channel count.*/
    CHECK_I64(op_channel_count(_of, out_li), specs[out_li].channels);
    CHECK_I64(op_head(_of, out_li)->channel_count,
     specs[out_li].channels);
    _link_counts[out_li] += ret;
    cumulative += ret;
    if (_check_positions) {
      /*The whole-file playback position advances in lockstep with the
         number of valid samples delivered: no sample is skipped or
         delivered twice on the timeline.*/
      CHECK_I64(op_pcm_tell(_of), cumulative);
    }
    if (_collected != NULL) {
      int chs;
      int i;
      chs = specs[out_li].channels;
      _collected[out_li] = (opus_int16 *)realloc(_collected[out_li],
       sizeof(**_collected) * (size_t)(_link_counts[out_li]));
      for (i = 0; i < ret; i++) {
        _collected[out_li][_link_counts[out_li] - ret + i] = buf[i * chs];
      }
      collected_total += ret;
    }
  }
  return cumulative;
}

/*Test 2: sequential decode of the seekable chain.*/
static void test_decode_sequential(void) {
  OggOpusFile *of;
  ogg_int64_t  counts[NLINKS];
  ogg_int64_t  cumulative;
  int          err;
  int          li;

  of = op_open_memory(chained.data, chained.len, &err);
  CHECK(of != NULL);
  if (of == NULL) return;

  cumulative = decode_all(of, counts, NULL, 1);

  /*Exactly the valid samples of each link were delivered...*/
  for (li = 0; li < NLINKS; li++) {
    CHECK_I64(counts[li], specs[li].valid);
  }
  /*...and nothing else: the file ends when all valid sound has been
     delivered.*/
  CHECK_I64(cumulative, total_valid);
  CHECK_I64(op_pcm_tell(of), total_valid);

  op_free(of);
}

/* ------------------------------------------------------------------ */
/* Test 3: the decoded content proves trimmed samples stay trimmed.     */

static double rms_of(const opus_int16 *_pcm, ogg_int64_t _n) {
  double       acc;
  ogg_int64_t  i;
  acc = 0;
  for (i = 0; i < _n; i++) acc += (double)_pcm[i] * _pcm[i];
  return sqrt(acc / (double)_n);
}

static void test_decode_content(void) {
  OggOpusFile *of;
  opus_int16  *link_pcm[NLINKS];
  ogg_int64_t  counts[NLINKS];
  int          err;
  int          li;

  of = op_open_memory(chained.data, chained.len, &err);
  CHECK(of != NULL);
  if (of == NULL) return;

  for (li = 0; li < NLINKS; li++) link_pcm[li] = NULL;
  decode_all(of, counts, link_pcm, 0);

  for (li = 0; li < NLINKS; li++) {
    const opus_int16 *pcm;
    ogg_int64_t       n;
    ogg_int64_t       i;
    ogg_int64_t       crossings;
    double            expected_crossings;
    double            head_rms;
    double            tail_rms;
    int               maxabs;

    pcm = link_pcm[li];
    n = counts[li];
    CHECK_I64(n, specs[li].valid);
    if (n <= 0) continue;

    /*The loud markers encoded into the pre-skip and end-trimmed regions
       (0.9 full scale) must never reach the output: the valid region
       peaks at 0.5 full scale.*/
    maxabs = 0;
    for (i = 0; i < n; i++) {
      int v = pcm[i] < 0 ? -(int)pcm[i] : (int)pcm[i];
      if (v > maxabs) maxabs = v;
    }
    CHECK(maxabs < (int)(0.61 * AMP_SCALE));
    /*And the valid audio is actually there, not replaced by silence.*/
    CHECK(maxabs > (int)(0.40 * AMP_SCALE));

    /*The first valid samples come from the start of the valid region
       (ramp amplitude ~0.1), proving the leading pre-skip samples were
       discarded rather than played.*/
    head_rms = rms_of(pcm, OP_MIN(960, n));
    CHECK(head_rms > 0.02 * AMP_SCALE);
    CHECK(head_rms < 0.17 * AMP_SCALE);

    /*The last valid samples come from the end of the valid region (ramp
       amplitude ~0.5), proving the valid tail was fully delivered and
       the trimmed tail was not appended.*/
    tail_rms = rms_of(pcm + n - OP_MIN(960, n), OP_MIN(960, n));
    CHECK(tail_rms > 0.28 * AMP_SCALE);
    CHECK(tail_rms < 0.44 * AMP_SCALE);

    /*The delivered samples are the link's own tone, in order: the
       zero-crossing rate must match the frequency encoded for this
       link.*/
    crossings = 0;
    for (i = 1; i < n; i++) {
      if ((pcm[i - 1] >= 0) != (pcm[i] >= 0)) crossings++;
    }
    expected_crossings = 2.0 * specs[li].freq * (double)n / SAMPLE_RATE;
    CHECK(crossings > 0.9 * expected_crossings);
    CHECK(crossings < 1.1 * expected_crossings);

    free(link_pcm[li]);
  }

  op_free(of);
}

/* ------------------------------------------------------------------ */
/* Test 4: whole-file positions map consistently onto per-link valid    */
/* samples when seeking.                                                */

static void test_seek_positions(void) {
  OggOpusFile *of;
  opus_int16   buf[READ_BUF_VALUES];
  ogg_int64_t  v0;
  ogg_int64_t  v1;
  ogg_int64_t  v2;
  ogg_int64_t  remaining;
  ogg_int64_t  pos;
  int          err;
  int          li;

  v0 = specs[0].valid;
  v1 = specs[1].valid;
  v2 = specs[2].valid;

  of = op_open_memory(chained.data, chained.len, &err);
  CHECK(of != NULL);
  if (of == NULL) return;

  /*Seek to the exact start of link 1: the whole-file position is the sum
     of the valid lengths of the preceding links.*/
  CHECK_I64(op_pcm_seek(of, v0), 0);
  CHECK_I64(op_pcm_tell(of), v0);
  li = -1;
  CHECK(op_read(of, buf, READ_BUF_VALUES, &li) > 0);
  CHECK_I64(li, 1);
  remaining = 0;
  op_pcm_seek(of, v0);
  for (;;) {
    int ret = op_read(of, buf, READ_BUF_VALUES, NULL);
    if (ret <= 0) break;
    remaining += ret;
  }
  CHECK_I64(remaining, v1 + v2);

  /*Seek to the exact start of link 2.*/
  CHECK_I64(op_pcm_seek(of, v0 + v1), 0);
  CHECK_I64(op_pcm_tell(of), v0 + v1);
  li = -1;
  CHECK(op_read(of, buf, READ_BUF_VALUES, &li) > 0);
  CHECK_I64(li, 2);
  remaining = 0;
  op_pcm_seek(of, v0 + v1);
  for (;;) {
    int ret = op_read(of, buf, READ_BUF_VALUES, NULL);
    if (ret <= 0) break;
    remaining += ret;
  }
  CHECK_I64(remaining, v2);

  /*Seek into the middle of link 1: the position stays consistent with
     the number of valid samples still to come.*/
  pos = v0 + v1 / 2;
  CHECK_I64(op_pcm_seek(of, pos), 0);
  CHECK_I64(op_pcm_tell(of), pos);
  remaining = 0;
  for (;;) {
    int ret = op_read(of, buf, READ_BUF_VALUES, NULL);
    if (ret <= 0) break;
    remaining += ret;
  }
  CHECK_I64(remaining, total_valid - pos);
  CHECK_I64(op_pcm_tell(of), total_valid);

  /*The last valid sample is the final seekable position; after decoding
     it, the stream is at end-of-file.*/
  CHECK_I64(op_pcm_seek(of, total_valid - 1), 0);
  CHECK_I64(op_pcm_tell(of), total_valid - 1);
  li = -1;
  CHECK_I64(op_read(of, buf, READ_BUF_VALUES, &li), 1);
  CHECK_I64(li, NLINKS - 1);
  CHECK_I64(op_pcm_tell(of), total_valid);
  CHECK_I64(op_read(of, buf, READ_BUF_VALUES, &li), 0);

  /*Positions outside the valid timeline are rejected: there is no
     sample at or beyond the total valid length.*/
  CHECK(op_pcm_seek(of, total_valid) < 0);
  CHECK(op_pcm_seek(of, -1) < 0);
  /*A failed seek leaves the position at end-of-stream, unchanged.*/
  CHECK_I64(op_pcm_tell(of), total_valid);

  /*Seeking back to the beginning re-exposes the whole timeline.*/
  CHECK_I64(op_pcm_seek(of, 0), 0);
  CHECK_I64(op_pcm_tell(of), 0);
  li = -1;
  CHECK(op_read(of, buf, READ_BUF_VALUES, &li) > 0);
  CHECK_I64(li, 0);

  op_free(of);
}

/* ------------------------------------------------------------------ */
/* Test 5: the same contract holds for an unseekable source, where      */
/* links are discovered as they are decoded.                            */

typedef struct {
  const unsigned char *data;
  size_t               len;
  size_t               pos;
} MemStream;

static int mem_read(void *_stream, unsigned char *_ptr, int _nbytes) {
  MemStream *m = (MemStream *)_stream;
  size_t     n;
  n = m->len - m->pos;
  if (n > (size_t)_nbytes) n = (size_t)_nbytes;
  memcpy(_ptr, m->data + m->pos, n);
  m->pos += n;
  return (int)n;
}

static void test_decode_unseekable(void) {
  OpusFileCallbacks  cb;
  MemStream          ms;
  OggOpusFile       *of;
  opus_int16         buf[READ_BUF_VALUES];
  ogg_int64_t        counts[NLINKS];
  ogg_int64_t        cumulative;
  ogg_int64_t        last_tell;
  int                err;
  int                li;
  int                cur;

  memset(&cb, 0, sizeof(cb));
  cb.read = mem_read;
  /*No seek/tell/close callbacks: an unseekable source.*/
  ms.data = chained.data;
  ms.len = chained.len;
  ms.pos = 0;

  of = op_open_callbacks(&ms, &cb, NULL, 0, &err);
  CHECK(of != NULL);
  if (of == NULL) return;

  CHECK(!op_seekable(of));
  /*The chain length is not knowable up front...*/
  CHECK_I64(op_link_count(of), 1);
  /*...and neither is the total valid length.*/
  CHECK(op_pcm_total(of, -1) < 0);

  for (li = 0; li < NLINKS; li++) counts[li] = 0;
  cumulative = 0;
  last_tell = 0;
  cur = 0;
  for (;;) {
    int ret;
    int out_li;
    out_li = -1;
    ret = op_read(of, buf, READ_BUF_VALUES, &out_li);
    CHECK(ret >= 0);
    if (ret < 0) break;
    if (ret == 0) break;
    CHECK(out_li >= 0 && out_li < NLINKS);
    if (out_li < 0 || out_li >= NLINKS) break;
    /*Logical links are still encountered in order, and each buffer
       carries the channel count of the link it was decoded from.*/
    CHECK(out_li >= cur);
    cur = out_li;
    CHECK_I64(op_current_link(of), cur);
    CHECK_I64(op_channel_count(of, -1), specs[cur].channels);
    counts[out_li] += ret;
    cumulative += ret;
    /*For an unseekable stream the PCM position restarts at 0 for each
       new link; within a link it never moves backwards.*/
    if (out_li == cur) {
      ogg_int64_t tell;
      tell = op_pcm_tell(of);
      CHECK(tell >= 0);
      CHECK(tell <= specs[out_li].valid);
      if (counts[out_li] > (ogg_int64_t)ret) {
        CHECK(tell >= last_tell);
      }
      last_tell = tell;
    }
  }

  /*Each link still contributes exactly its own valid samples, and the
     stream ends exactly when they have all been delivered.*/
  for (li = 0; li < NLINKS; li++) {
    CHECK_I64(counts[li], specs[li].valid);
  }
  CHECK_I64(cumulative, total_valid);
  CHECK_I64(op_current_link(of), NLINKS - 1);
  CHECK_I64(op_pcm_tell(of), specs[NLINKS - 1].valid);
  /*EOF is stable.*/
  CHECK_I64(op_read(of, buf, READ_BUF_VALUES, NULL), 0);

  op_free(of);
}

/* ------------------------------------------------------------------ */

int main(void) {
  if (build_fixture() != 0) {
    fprintf(stderr, "failed to build chained test fixture\n");
    return 2;
  }
  fprintf(stderr, "fixture: %zu bytes, %d links, %lld total valid samples\n",
   chained.len, NLINKS, (long long)total_valid);
  {
    int li;
    for (li = 0; li < NLINKS; li++) {
      fprintf(stderr,
       "  link %d: serial=%u channels=%d preskip=%d decoded=%lld valid=%lld\n",
       li, (unsigned)specs[li].serial, specs[li].channels, specs[li].preskip,
       (long long)specs[li].decoded, (long long)specs[li].valid);
    }
  }

  test_info();
  test_decode_sequential();
  test_decode_content();
  test_seek_positions();
  test_decode_unseekable();

  free(chained.data);
  fprintf(stderr, "%d checks, %d failures\n", nchecks, nfailures);
  if (nfailures == 0) {
    printf("PASS: %d checks\n", nchecks);
    return 0;
  }
  printf("FAIL: %d of %d checks failed\n", nfailures, nchecks);
  return 1;
}
