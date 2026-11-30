/********************************************************************
 *                                                                  *
 * THIS FILE IS PART OF THE libopusfile SOFTWARE CODEC SOURCE CODE. *
 * USE, DISTRIBUTION AND REPRODUCTION OF THIS LIBRARY SOURCE IS     *
 * GOVERNED BY A BSD-STYLE SOURCE LICENSE INCLUDED WITH THIS SOURCE *
 * IN 'COPYING'. PLEASE READ THESE TERMS BEFORE DISTRIBUTING.       *
 *                                                                  *
 ********************************************************************/

/*Tests for the public prefix-handoff and stream-ownership contracts of
   op_test_callbacks(), op_test_open(), op_open_callbacks(), and op_free().

  The scenario under test is an access layer that first reads a prefix of an
   Opus stream to identify its format, and then hands that prefix to
   libopusfile together with the rest of the continuous byte stream.
  The assertions below follow only the documented public API:

  1. The prefix bytes and the bytes subsequently delivered through the read
      callback form one continuous code stream, so the decoded audio must
      start at the beginning of the material and be identical to opening the
      same stream without a prefix.
     The information available from a partially opened stream
      (serial number, channel count, OpusHead, tags) must match the identity
      of the audio delivered once opening completes.

  2. Close responsibility:
      - On a successful open, the stream belongs to the OggOpusFile and its
         close callback is invoked exactly once, from op_free().
      - If a partially opened stream is discarded without ever finishing the
         open, op_free() still owns and closes it exactly once.
      - If opening fails, libopusfile does not take ownership: the close
         callback is not invoked, and the application closes the stream
         itself.
     These rules hold regardless of whether the input supports seeking.*/

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <opusfile.h>

/*A deterministic in-memory stream with an instrumented close callback.
  It can be configured as seekable or unseekable, and its read callback can
   be made to fail once the read position reaches a given offset, or
   unconditionally once a sticky failure has been armed.*/
typedef struct TestStream {
  const unsigned char *data;
  long                 size;
  long                 pos;
  int                  seekable;
  long                 fail_after;
  int                  fail_now;
  int                  close_count;
} TestStream;

static int test_stream_read(void *_stream, unsigned char *_ptr, int _nbytes) {
  TestStream *ts;
  long        avail;
  ts=(TestStream *)_stream;
  if(ts->fail_now)return -1;
  if(ts->fail_after>=0 && ts->pos>=ts->fail_after)return -1;
  avail=ts->size-ts->pos;
  if(avail<=0)return 0;
  if(_nbytes>avail)_nbytes=(int)avail;
  memcpy(_ptr,ts->data+ts->pos,(size_t)_nbytes);
  ts->pos+=_nbytes;
  return _nbytes;
}

static int test_stream_seek(void *_stream, opus_int64 _offset, int _whence) {
  TestStream *ts;
  long        new_pos;
  ts=(TestStream *)_stream;
  if(!ts->seekable)return -1;
  if(_whence==SEEK_SET)new_pos=(long)_offset;
  else if(_whence==SEEK_CUR)new_pos=ts->pos+(long)_offset;
  else new_pos=ts->size+(long)_offset;
  if(new_pos<0)return -1;
  ts->pos=new_pos;
  return 0;
}

static opus_int64 test_stream_tell(void *_stream) {
  TestStream *ts;
  ts=(TestStream *)_stream;
  return ts->seekable?(opus_int64)ts->pos:-1;
}

static int test_stream_close(void *_stream) {
  ((TestStream *)_stream)->close_count++;
  return 0;
}

static void test_stream_init(TestStream *_ts,
 const unsigned char *_data, long _size, int _seekable) {
  _ts->data=_data;
  _ts->size=_size;
  _ts->pos=0;
  _ts->seekable=_seekable;
  _ts->fail_after=-1;
  _ts->fail_now=0;
  _ts->close_count=0;
}

static unsigned char *load_file(const char *_path, long *_size) {
  FILE          *fp;
  long           nbytes;
  unsigned char *buffer;
  fp=fopen(_path,"rb");
  if(fp==NULL)return NULL;
  if(fseek(fp,0,SEEK_END)==-1) {
    fclose(fp);
    return NULL;
  }
  nbytes=ftell(fp);
  if(nbytes<0) {
    fclose(fp);
    return NULL;
  }
  if(fseek(fp,0,SEEK_SET)==-1) {
    fclose(fp);
    return NULL;
  }
  buffer=(unsigned char *)malloc((size_t)nbytes);
  if(buffer==NULL) {
    fclose(fp);
    return NULL;
  }
  if(fread(buffer,1,(size_t)nbytes,fp)!=(size_t)nbytes) {
    free(buffer);
    fclose(fp);
    return NULL;
  }
  fclose(fp);
  *_size=nbytes;
  return buffer;
}

/*Loads the Opus fixture, honoring OPUSFILE_TEST_SAMPLE and otherwise trying
   a few locations relative to the test working directory.*/
static unsigned char *load_sample(long *_size) {
  static const char *const candidates[]={
    "sample.opus",
    "../sample.opus",
    "build/sample.opus",
    "../build/sample.opus",
    "tests/sample.opus"
  };
  const char *env_path;
  size_t      i;
  env_path=getenv("OPUSFILE_TEST_SAMPLE");
  if(env_path!=NULL)return load_file(env_path,_size);
  for(i=0; i<sizeof(candidates)/sizeof(candidates[0]); i++) {
    unsigned char *data;
    data=load_file(candidates[i],_size);
    if(data!=NULL)return data;
  }
  return NULL;
}

/*48 kHz, enough room for the half-second mono fixture and a safety margin.*/
#define TEST_PCM_CAP 48000

static long decode_all(OggOpusFile *_of, float *_pcm, long _cap) {
  long total;
  total=0;
  for(;;) {
    int li;
    int r;
    r=op_read_float(_of,_pcm+total,(int)(_cap-total),&li);
    if(r<0)return r;
    if(r==0)break;
    total+=r;
    if(total>_cap)return OP_EFAULT;
  }
  return total;
}

static int tests_run;
static int tests_failed;

#define CHECK(_cond) \
  do { \
    if(!(_cond)) { \
      printf("  FAIL: %s (line %d)\n",#_cond,__LINE__); \
      *_failed=1; \
    } \
  } while(0)

#define RUN_TEST(_name) \
  do { \
    int failed; \
    failed=0; \
    tests_run++; \
    printf("RUN %s\n",#_name); \
    _name(&failed); \
    if(failed) { \
      tests_failed++; \
      printf("  %s: FAILED\n",#_name); \
    } \
    else printf("  %s: ok\n",#_name); \
  } while(0)

/*The fixture is a single-link, 48 kHz mono stream of 24000 PCM samples.
  These are the values the tests compare identity against; they are also
   reported by the public info API rather than hard-coded decoder output.*/
#define EXPECTED_PCM_SAMPLES 24000L

/*Reference decode with no prefix handoff.*/
static void decode_reference(const OpusFileCallbacks *_cb,
 const unsigned char *_data, long _size, float *_pcm, long *_nsamples,
 opus_uint32 *_serial, int *_channels) {
  TestStream   ts;
  OggOpusFile *of;
  int          err;
  test_stream_init(&ts,_data,_size,1);
  of=op_open_callbacks(&ts,_cb,NULL,0,&err);
  if(of==NULL) {
    *_nsamples=err;
    return;
  }
  *_serial=op_serialno(of,-1);
  *_channels=op_channel_count(of,-1);
  *_nsamples=decode_all(of,_pcm,TEST_PCM_CAP);
  op_free(of);
}

/*1a. Every prefix length, on both seekable and unseekable streams, must
      reconstruct the exact same continuous PCM stream as a direct open.*/
static void test_prefix_handoff_audio_identity(int *_failed) {
  static const long prefix_lengths[]={0,19,47,137,500};
  OpusFileCallbacks cb;
  TestStream        ts;
  OggOpusFile      *of;
  float            *ref_pcm;
  float            *got_pcm;
  long              ref_nsamples;
  opus_uint32       ref_serial;
  int               ref_channels;
  long              data_size;
  unsigned char    *data;
  int               seekable;
  size_t            i;
  data=load_sample(&data_size);
  CHECK(data!=NULL);
  if(data==NULL)return;
  cb.read=test_stream_read;
  cb.seek=test_stream_seek;
  cb.tell=test_stream_tell;
  cb.close=test_stream_close;
  ref_pcm=(float *)malloc(sizeof(float)*TEST_PCM_CAP);
  got_pcm=(float *)malloc(sizeof(float)*TEST_PCM_CAP);
  CHECK(ref_pcm!=NULL && got_pcm!=NULL);
  decode_reference(&cb,data,data_size,ref_pcm,&ref_nsamples,
   &ref_serial,&ref_channels);
  CHECK(ref_nsamples==EXPECTED_PCM_SAMPLES);
  for(seekable=0; seekable<=1; seekable++) {
    for(i=0; i<sizeof(prefix_lengths)/sizeof(prefix_lengths[0]); i++) {
      long prefix;
      int  err;
      long got_nsamples;
      prefix=prefix_lengths[i];
      if(prefix>data_size)continue;
      test_stream_init(&ts,data,data_size,seekable);
      /*The application has already consumed exactly prefix bytes.*/
      ts.pos=prefix;
      of=op_test_callbacks(&ts,&cb,data,(size_t)prefix,&err);
      CHECK(of!=NULL);
      if(of==NULL)continue;
      CHECK(op_seekable(of)==seekable);
      err=op_test_open(of);
      CHECK(err==0);
      if(err!=0) {
        op_free(of);
        continue;
      }
      got_nsamples=decode_all(of,got_pcm,TEST_PCM_CAP);
      /*Formal playback starts at the beginning of the material: the same
        number of samples and byte-identical PCM to the direct open.*/
      CHECK(got_nsamples==ref_nsamples);
      CHECK(memcmp(ref_pcm,got_pcm,
       (size_t)ref_nsamples*sizeof(float))==0);
      CHECK(op_serialno(of,-1)==ref_serial);
      CHECK(op_channel_count(of,-1)==ref_channels);
      op_free(of);
      /*Successful open: exactly one close, delivered by op_free().*/
      CHECK(ts.close_count==1);
    }
  }
  free(ref_pcm);
  free(got_pcm);
  free(data);
}

/*1b. The identity exposed by the trial open (op_test_callbacks) must be the
      same stream that is delivered after op_test_open() completes.*/
static void test_partial_open_identity_matches_finished_open(int *_failed) {
  OpusFileCallbacks cb;
  TestStream        ts;
  OggOpusFile      *of;
  long              data_size;
  unsigned char    *data;
  int               seekable;
  int               err;
  data=load_sample(&data_size);
  CHECK(data!=NULL);
  if(data==NULL)return;
  cb.read=test_stream_read;
  cb.seek=test_stream_seek;
  cb.tell=test_stream_tell;
  cb.close=test_stream_close;
  for(seekable=0; seekable<=1; seekable++) {
    opus_uint32     partial_serial;
    int             partial_channels;
    OpusHead        partial_head;
    int             partial_comments;
    char            partial_vendor[128];
    const OpusHead *finished_head;
    const OpusTags *finished_tags;
    test_stream_init(&ts,data,data_size,seekable);
    ts.pos=137;
    of=op_test_callbacks(&ts,&cb,data,137,&err);
    CHECK(of!=NULL);
    if(of==NULL)continue;
    /*These are the queries the documentation permits on a partial open.
      op_head()/op_tags() return pointers into library-owned storage that may
       be reallocated when opening completes, so snapshot everything by
       value now.*/
    partial_serial=op_serialno(of,0);
    partial_channels=op_channel_count(of,0);
    partial_head=*op_head(of,0);
    partial_comments=op_tags(of,0)->comments;
    CHECK(op_tags(of,0)->vendor!=NULL);
    CHECK(strlen(op_tags(of,0)->vendor)<sizeof(partial_vendor));
    strcpy(partial_vendor,op_tags(of,0)->vendor);
    CHECK(partial_head.version==1);
    CHECK(partial_head.channel_count>=1);
    err=op_test_open(of);
    CHECK(err==0);
    finished_head=op_head(of,0);
    finished_tags=op_tags(of,0);
    CHECK(op_serialno(of,0)==partial_serial);
    CHECK(op_channel_count(of,0)==partial_channels);
    CHECK(memcmp(&partial_head,finished_head,
     sizeof(partial_head))==0);
    CHECK(finished_tags->comments==partial_comments);
    CHECK(finished_tags->vendor!=NULL &&
     strcmp(finished_tags->vendor,partial_vendor)==0);
    op_free(of);
    CHECK(ts.close_count==1);
  }
  free(data);
}

/*1c. A partially opened stream cannot deliver audio yet; reads must be
      rejected with OP_EINVAL until op_test_open() succeeds, and a second
      completion attempt must also fail.*/
static void test_partial_open_rejects_audio_and_double_open(int *_failed) {
  OpusFileCallbacks cb;
  TestStream        ts;
  OggOpusFile      *of;
  long              data_size;
  unsigned char    *data;
  int               err;
  int               li;
  float             pcm[5760];
  data=load_sample(&data_size);
  CHECK(data!=NULL);
  if(data==NULL)return;
  cb.read=test_stream_read;
  cb.seek=test_stream_seek;
  cb.tell=test_stream_tell;
  cb.close=test_stream_close;
  test_stream_init(&ts,data,data_size,0);
  ts.pos=47;
  of=op_test_callbacks(&ts,&cb,data,47,&err);
  CHECK(of!=NULL);
  if(of==NULL) {
    free(data);
    return;
  }
  CHECK(op_read_float(of,pcm,5760,&li)==OP_EINVAL);
  CHECK(op_read_float_stereo(of,pcm,5760)==OP_EINVAL);
  CHECK(op_test_open(of)==0);
  /*The stream is no longer in the partially opened state.*/
  CHECK(op_test_open(of)==OP_EINVAL);
  op_free(of);
  CHECK(ts.close_count==1);
  free(data);
}

/*2a. Successful open through op_open_callbacks() with a prefix: the library
      takes ownership and closes exactly once, on op_free().*/
static void test_successful_open_owns_and_closes_stream(int *_failed) {
  OpusFileCallbacks cb;
  TestStream        ts;
  OggOpusFile      *of;
  long              data_size;
  unsigned char    *data;
  int               seekable;
  int               err;
  data=load_sample(&data_size);
  CHECK(data!=NULL);
  if(data==NULL)return;
  cb.read=test_stream_read;
  cb.seek=test_stream_seek;
  cb.tell=test_stream_tell;
  cb.close=test_stream_close;
  for(seekable=0; seekable<=1; seekable++) {
    test_stream_init(&ts,data,data_size,seekable);
    ts.pos=47;
    of=op_open_callbacks(&ts,&cb,data,47,&err);
    CHECK(of!=NULL);
    CHECK(err==0);
    if(of==NULL)continue;
    CHECK(op_seekable(of)==seekable);
    /*Ownership has transferred: no close before op_free().*/
    CHECK(ts.close_count==0);
    op_free(of);
    CHECK(ts.close_count==1);
    /*op_free() must not close twice.*/
    op_free(NULL);
    CHECK(ts.close_count==1);
  }
  free(data);
}

/*2b. Abandoning playback after a successful trial open: op_free() on a
      partially opened stream still honors the close responsibility.*/
static void test_discard_partial_open_closes_stream(int *_failed) {
  OpusFileCallbacks cb;
  TestStream        ts;
  OggOpusFile      *of;
  long              data_size;
  unsigned char    *data;
  int               seekable;
  int               err;
  data=load_sample(&data_size);
  CHECK(data!=NULL);
  if(data==NULL)return;
  cb.read=test_stream_read;
  cb.seek=test_stream_seek;
  cb.tell=test_stream_tell;
  cb.close=test_stream_close;
  for(seekable=0; seekable<=1; seekable++) {
    test_stream_init(&ts,data,data_size,seekable);
    ts.pos=137;
    of=op_test_callbacks(&ts,&cb,data,137,&err);
    CHECK(of!=NULL);
    if(of==NULL)continue;
    /*The application decides not to play and never calls op_test_open().*/
    CHECK(ts.close_count==0);
    op_free(of);
    CHECK(ts.close_count==1);
  }
  free(data);
}

/*2c. Failure while opening: libopusfile does not take ownership and must not
      close the stream. The application retains and closes it itself.
      Exercised through both the combined op_open_callbacks() and the
      two-step op_test_callbacks()/op_test_open() failure paths.*/
static void test_failed_open_leaves_stream_with_caller(int *_failed) {
  OpusFileCallbacks cb;
  TestStream        ts;
  OggOpusFile      *of;
  long              data_size;
  unsigned char    *data;
  unsigned char     garbage[256];
  int               seekable;
  int               err;
  data=load_sample(&data_size);
  CHECK(data!=NULL);
  if(data==NULL)return;
  cb.read=test_stream_read;
  cb.seek=test_stream_seek;
  cb.tell=test_stream_tell;
  cb.close=test_stream_close;
  memset(garbage,'x',sizeof(garbage));
  for(seekable=0; seekable<=1; seekable++) {
    /*Unrecognizable data: the trial open itself fails.*/
    test_stream_init(&ts,garbage,(long)sizeof(garbage),seekable);
    of=op_test_callbacks(&ts,&cb,NULL,0,&err);
    CHECK(of==NULL);
    CHECK(err==OP_ENOTFORMAT);
    CHECK(ts.close_count==0);
    /*The caller is still the owner and discharges the close itself.*/
    CHECK(test_stream_close(&ts)==0);
    CHECK(ts.close_count==1);

    /*Read error during the trial open.*/
    test_stream_init(&ts,data,data_size,seekable);
    ts.fail_after=200;
    of=op_test_callbacks(&ts,&cb,NULL,0,&err);
    CHECK(of==NULL);
    CHECK(err==OP_EREAD);
    CHECK(ts.close_count==0);
    CHECK(test_stream_close(&ts)==0);
    CHECK(ts.close_count==1);

    /*The same failure through the one-shot entry point.*/
    test_stream_init(&ts,data,data_size,seekable);
    ts.fail_after=200;
    of=op_open_callbacks(&ts,&cb,NULL,0,&err);
    CHECK(of==NULL);
    CHECK(err==OP_EREAD);
    CHECK(ts.close_count==0);
    CHECK(test_stream_close(&ts)==0);
    CHECK(ts.close_count==1);
  }
  free(data);
}

/*2d. The documented seekable-position precondition: with a working seek/tell
      pair, the position reported at open time must equal the number of
      handed-off prefix bytes. A mismatch fails with OP_EINVAL and no close.*/
static void test_seekable_position_mismatch_fails_without_close(int *_failed) {
  OpusFileCallbacks cb;
  TestStream        ts;
  OggOpusFile      *of;
  long              data_size;
  unsigned char    *data;
  int               err;
  data=load_sample(&data_size);
  CHECK(data!=NULL);
  if(data==NULL)return;
  cb.read=test_stream_read;
  cb.seek=test_stream_seek;
  cb.tell=test_stream_tell;
  cb.close=test_stream_close;
  /*47 prefix bytes claimed, but the stream position is elsewhere.*/
  test_stream_init(&ts,data,data_size,1);
  ts.pos=100;
  of=op_test_callbacks(&ts,&cb,data,47,&err);
  CHECK(of==NULL);
  CHECK(err==OP_EINVAL);
  CHECK(ts.close_count==0);
  CHECK(test_stream_close(&ts)==0);
  CHECK(ts.close_count==1);
  /*A seek callback that succeeds while tell is missing likewise fails with
     OP_EINVAL and leaves the stream with the caller.*/
  cb.tell=NULL;
  test_stream_init(&ts,data,data_size,1);
  of=op_test_callbacks(&ts,&cb,NULL,0,&err);
  CHECK(of==NULL);
  CHECK(err==OP_EINVAL);
  CHECK(ts.close_count==0);
  CHECK(test_stream_close(&ts)==0);
  CHECK(ts.close_count==1);
  free(data);
}

/*2e. A completion failure after a successful trial open: the documentation
      makes the caller responsible for op_free() even then.
      Because the completion fails, libopusfile does not keep the stream:
      freeing the failed handle must not invoke the close callback, and the
      application remains responsible for closing the stream itself.
      A seekable stream must re-read its data during completion; arming a
      sticky read failure after the trial open forces that phase to fail.*/
static void test_completion_failure_freed_without_taking_stream(int *_failed) {
  OpusFileCallbacks cb;
  TestStream        ts;
  OggOpusFile      *of;
  long              data_size;
  unsigned char    *data;
  int               err;
  data=load_sample(&data_size);
  CHECK(data!=NULL);
  if(data==NULL)return;
  cb.read=test_stream_read;
  cb.seek=test_stream_seek;
  cb.tell=test_stream_tell;
  cb.close=test_stream_close;
  test_stream_init(&ts,data,data_size,1);
  of=op_test_callbacks(&ts,&cb,NULL,0,&err);
  CHECK(of!=NULL);
  if(of==NULL) {
    free(data);
    return;
  }
  CHECK(ts.close_count==0);
  /*The trial open succeeded and consumed some data; now every further read
     fails, so the seekable completion cannot re-read the headers.*/
  ts.fail_now=1;
  err=op_test_open(of);
  CHECK(err<0);
  /*The failed handle still has to be released...*/
  op_free(of);
  /*...but the failed completion deliberately does not auto-close the stream:
     the callback must not have run, and the caller discharges it itself.*/
  CHECK(ts.close_count==0);
  CHECK(test_stream_close(&ts)==0);
  CHECK(ts.close_count==1);
  free(data);
}

int main(void) {
  long fixture_size;
  unsigned char *fixture;
  /*Automake's conventional exit status for a skipped test is 77.*/
  fixture=load_sample(&fixture_size);
  if(fixture==NULL) {
    printf("SKIP: no Opus test sample found; set OPUSFILE_TEST_SAMPLE\n");
    return 77;
  }
  free(fixture);
  RUN_TEST(test_prefix_handoff_audio_identity);
  RUN_TEST(test_partial_open_identity_matches_finished_open);
  RUN_TEST(test_partial_open_rejects_audio_and_double_open);
  RUN_TEST(test_successful_open_owns_and_closes_stream);
  RUN_TEST(test_discard_partial_open_closes_stream);
  RUN_TEST(test_failed_open_leaves_stream_with_caller);
  RUN_TEST(test_seekable_position_mismatch_fails_without_close);
  RUN_TEST(test_completion_failure_freed_without_taking_stream);
  printf("\n%d tests run, %d failed\n",tests_run,tests_failed);
  return tests_failed==0?0:1;
}
