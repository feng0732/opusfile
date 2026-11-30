/********************************************************************
 *                                                                  *
 * Test fixtures for the libopusfile decode-callback test suite.    *
 *                                                                  *
 * The fixtures are synthesized at runtime through the *public*    *
 * APIs of libogg and libopus (ogg_stream_*, opus_multistream_*),  *
 * and are consumed only through the public libopusfile API        *
 * (op_open_memory, op_read, op_read_float, ...). No private       *
 * symbol or struct field of libopusfile is referenced by the      *
 * tests, so the expectations below are derived exclusively from    *
 * the documented contracts in include/opusfile.h and the gain     *
 * formula published there.                                         *
 *                                                                  *
 ********************************************************************/
#if !defined(OPF_TEST_FIXTURES_H)
#define OPF_TEST_FIXTURES_H (1)

#include <ogg/ogg.h>
#include <opusfile.h>

/*Description of the Ogg Opus stream the fixture builder should emit.
  The signal itself is a deterministic, band-limited sine wave shared by
   every channel, so that energy and clipping assertions stay reproducible
   without depending on any internal computation of the library under test.*/
typedef struct OpfFixtureSpec{
  /*Number of audio channels: 1 for mono, 2 for stereo (mapping family 0).*/
  int          channels;
  /*Value to write into OpusHead.output_gain, in Q8 dB.*/
  int          header_gain_q8;
  /*Value to write into an R128_TRACK_GAIN tag, in Q8 dB.
    INT_MIN means "do not add the tag".*/
  int          track_gain_q8;
  /*Value to write into an R128_ALBUM_GAIN tag, in Q8 dB.
    INT_MIN means "do not add the tag".*/
  int          album_gain_q8;
  /*Number of 960-sample Opus frames to encode.*/
  int          nframes;
  /*Peak amplitude of the generated float signal, in [0,1).*/
  float        amplitude;
  /*Frequency of the generated sine, in Hz.*/
  float        frequency_hz;
  /*0-based index of an audio packet to replace with undecodable garbage
     (an oversized random-looking payload that libopus rejects with
     OPUS_INVALID_PACKET). -1 means every packet is a valid encoding.
     Used to exercise the library-side bad-packet error path.*/
  int          garbage_packet_index;
} OpfFixtureSpec;

typedef struct OpfFixture{
  unsigned char *data;
  long           size;
  /*Number of PCM samples per channel encoded (before pre-skip trimming).*/
  int            raw_samples_per_channel;
  /*Pre-skip written into the OpusHead.*/
  int            pre_skip;
} OpfFixture;

/*Build an in-memory, seekable Ogg Opus stream from the given spec.
  Returns 0 on success. The buffer must be released with opf_fixture_clear().*/
int opf_fixture_build(OpfFixture *_fixture,const OpfFixtureSpec *_spec);

void opf_fixture_clear(OpfFixture *_fixture);

/*Open a fixture through the public memory callback API.
  Fails the running test if the stream cannot be opened.*/
OggOpusFile *opf_fixture_open(const OpfFixture *_fixture);

/*Fill _pcm with the deterministic reference signal (interleaved, 48 kHz).
  This is the signal that was handed to the encoder, expressed independently
   of anything libopusfile computes.*/
void opf_ref_signal(float *_pcm,int _nsamples,int _nchannels,
 float _amplitude,float _frequency_hz);

#endif
