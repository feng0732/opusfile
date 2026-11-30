/*Standalone verification harness for op_link_bitrate_info().
  Not part of the library build.*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <opusfile.h>

static void print_info(const char *tag,const OpusLinkBitrateInfo *info){
  printf("%s file=%lld overhead=%lld audio=%lld samples=%lld "
   "mux_br=%d audio_br=%d flags=0x%x\n",tag,
   (long long)info->file_bytes,(long long)info->mux_overhead_bytes,
   (long long)info->audio_packet_bytes,(long long)info->playable_samples,
   info->mux_bitrate,info->audio_bitrate,info->flags);
}

static int die(const char *what,int ret){
  fprintf(stderr,"%s failed: %d\n",what,ret);
  return 1;
}

/*Streaming (unseekable) memory callbacks.*/
typedef struct{
  const unsigned char *data;
  opus_int64           size;
  opus_int64           pos;
} MemNoSeek;

static int ns_read(void *_stream,unsigned char *_ptr,int _nbytes){
  MemNoSeek *ms=(MemNoSeek *)_stream;
  int n;
  if(ms->pos>=ms->size)return 0;
  n=(int)(ms->size-ms->pos<_nbytes?ms->size-ms->pos:_nbytes);
  memcpy(_ptr,ms->data+ms->pos,n);
  ms->pos+=n;
  return n;
}
static int ns_seek(void *_stream,opus_int64 _offset,int _whence){
  (void)_stream;(void)_offset;(void)_whence;return -1;
}
static opus_int64 ns_tell(void *_stream){
  return ((MemNoSeek *)_stream)->pos;
}

int main(int argc,char **argv){
  OggOpusFile *of;
  OpusLinkBitrateInfo info;
  OpusLinkBitrateInfo whole;
  long long sum_file,sum_audio,sum_overhead,sum_samples;
  int nlinks,li,ret;
  int err;
  if(argc<2){fprintf(stderr,"usage: %s file.opus ...\n",argv[0]);return 2;}
  for(int ai=1;ai<argc;ai++){
    const char *path=argv[ai];
    printf("== %s ==\n",path);
    of=op_open_file(path,&err);
    if(of==NULL)return die("op_open_file",err);
    nlinks=op_link_count(of);
    printf("nlinks=%d seekable=%d raw_total(-1)=%lld "
     "pcm_total(-1)=%lld op_bitrate(-1)=%d\n",nlinks,op_seekable(of),
     (long long)op_raw_total(of,-1),
     (long long)op_pcm_total(of,-1),op_bitrate(of,-1));
    ret=op_link_bitrate_info(of,-1,&whole);
    if(ret<0)return die("op_link_bitrate_info(-1)",ret);
    print_info("whole ",&whole);
    sum_file=sum_audio=sum_overhead=sum_samples=0;
    for(li=0;li<nlinks;li++){
      char tag[32];
      ret=op_link_bitrate_info(of,li,&info);
      if(ret<0){fprintf(stderr,"link %d failed: %d\n",li,ret);return 1;}
      snprintf(tag,sizeof(tag),"link%d ",li);
      print_info(tag,&info);
      /*Invariant: file_bytes == overhead + audio.*/
      if(info.file_bytes!=info.mux_overhead_bytes+
       info.audio_packet_bytes){
        fprintf(stderr,"invariant failed on link %d\n",li);return 1;
      }
      /*Recomputability of the bitrates.*/
      if(info.playable_samples>0){
        long long expect_audio=(info.audio_packet_bytes*8LL*48000+
         info.playable_samples/2)/info.playable_samples;
        long long expect_mux=(info.mux_overhead_bytes*8LL*48000+
         info.playable_samples/2)/info.playable_samples;
        if(expect_audio!=info.audio_bitrate||
         expect_mux!=info.mux_bitrate){
          fprintf(stderr,"bitrate recompute mismatch on link %d\n",li);
          return 1;
        }
        /*Consistency with the existing single-average API.*/
        int total_br=op_bitrate(of,li);
        long long summed=(long long)info.audio_bitrate+info.mux_bitrate;
        if(abs(total_br-(int)summed)>2){
          fprintf(stderr,"op_bitrate(%d)=%d != mux+audio=%lld\n",li,
           total_br,summed);return 1;
        }
      }
      /*Raw size attribution matches op_raw_total().*/
      if(info.file_bytes!=op_raw_total(of,li)){
        fprintf(stderr,"file_bytes mismatch on link %d: %lld vs %lld\n",li,
         (long long)info.file_bytes,(long long)op_raw_total(of,li));
        return 1;
      }
      if(info.playable_samples!=op_pcm_total(of,li)){
        fprintf(stderr,"samples mismatch on link %d: %lld vs %lld\n",li,
         (long long)info.playable_samples,(long long)op_pcm_total(of,li));
        return 1;
      }
      sum_file+=info.file_bytes;
      sum_audio+=info.audio_packet_bytes;
      sum_overhead+=info.mux_overhead_bytes;
      sum_samples+=info.playable_samples;
    }
    if(sum_file!=whole.file_bytes||sum_audio!=whole.audio_packet_bytes||
     sum_overhead!=whole.mux_overhead_bytes||
     sum_samples!=whole.playable_samples){
      fprintf(stderr,"whole/link sum mismatch\n");return 1;
    }
    /*Idempotency: a second whole-stream query gives identical numbers.*/
    {
      OpusLinkBitrateInfo again;
      ret=op_link_bitrate_info(of,-1,&again);
      if(ret<0)return die("repeat query",ret);
      if(memcmp(&again,&whole,sizeof(again))!=0){
        fprintf(stderr,"idempotency failed\n");return 1;
      }
    }
    /*Error cases.*/
    if(op_link_bitrate_info(of,nlinks,&info)!=-131){
      fprintf(stderr,"expected OP_EINVAL for bad link index\n");return 1;
    }
    /*Playback-state preservation: decode, query, compare tell positions and
       continue decoding.*/
    {
      ogg_int64_t raw_before,pcm_before,raw_after,pcm_after;
      float pcm1[960*2];
      float pcm2[960*2];
      int n1,n2,n3;
      n1=op_read_float(of,pcm1,960,NULL);
      if(n1<0)return die("op_read_float#1",n1);
      raw_before=op_raw_tell(of);
      pcm_before=op_pcm_tell(of);
      ret=op_link_bitrate_info(of,0,&info);
      if(ret<0)return die("query during playback",ret);
      raw_after=op_raw_tell(of);
      pcm_after=op_pcm_tell(of);
      if(raw_before!=raw_after||pcm_before!=pcm_after){
        fprintf(stderr,"tell positions changed by the info query\n");
        return 1;
      }
      n2=op_read_float(of,pcm2,960,NULL);
      if(n2<0)return die("op_read_float#2",n2);
      /*Instant bitrate tracking must still function after the query.*/
      {
        int ibr=op_bitrate_instant(of);
        if(ibr<0&&ibr!=OP_FALSE){
          fprintf(stderr,"op_bitrate_instant failed: %d\n",ibr);return 1;
        }
      }
      n3=op_read_float(of,pcm2,960,NULL);
      if(n3<0)return die("op_read_float#3",n3);
      (void)pcm1;
    }
    op_free(of);

    /*Unseekable source: the query must fail with OP_ENOSEEK.*/
    {
      FILE *f=fopen(path,"rb");
      unsigned char *buf;
      long fsz;
      OpusFileCallbacks cb;
      MemNoSeek ms;
      if(f==NULL){fprintf(stderr,"cannot reopen %s\n",path);return 1;}
      fseek(f,0,SEEK_END);fsz=ftell(f);fseek(f,0,SEEK_SET);
      buf=malloc((size_t)fsz);
      if(fread(buf,1,(size_t)fsz,f)!=(size_t)fsz){
        fprintf(stderr,"short read\n");return 1;
      }
      fclose(f);
      ms.data=buf;ms.size=fsz;ms.pos=0;
      cb.read=ns_read;cb.seek=ns_seek;cb.tell=ns_tell;cb.close=NULL;
      of=op_open_callbacks(&ms,&cb,NULL,0,&err);
      if(of==NULL){fprintf(stderr,"unseekable open failed: %d\n",err);
       free(buf);return 1;}
      if(op_seekable(of)!=0){fprintf(stderr,"expected unseekable\n");
       return 1;}
      ret=op_link_bitrate_info(of,0,&info);
      if(ret!=OP_ENOSEEK){
        fprintf(stderr,"expected OP_ENOSEEK, got %d\n",ret);return 1;
      }
      op_free(of);
      free(buf);
    }
    printf("OK\n\n");
  }
  return 0;
}
