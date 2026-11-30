/*Verification for the per-link playback notification feature.*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <opusfile.h>

#define MAX_RECORDS 16

typedef struct LinkRecord LinkRecord;
struct LinkRecord{
  int           li;
  opus_uint32   serialno;
  OpusHead      head;
  OpusTags      tags;
  long          delivered_at;  /*total PCM samples returned when it fired*/
  int           have;
};

typedef struct CbState CbState;
struct CbState{
  LinkRecord rec[MAX_RECORDS];
  int        nrec;
  long       total_delivered;
};

static const char *title_of(const OpusTags *_tags){
  return opus_tags_query(_tags,"TITLE",0);
}

static void link_change_cb(void *_ctx,int _li,opus_uint32 _serialno,
 const OpusHead *_head,OpusTags *_tags){
  CbState *st;
  LinkRecord *r;
  st=(CbState *)_ctx;
  if(st->nrec>=MAX_RECORDS){
    fprintf(stderr,"FAIL: too many notifications\n");
    exit(1);
  }
  r=&st->rec[st->nrec++];
  r->li=_li;
  r->serialno=_serialno;
  r->head=*_head;
  /*Take ownership of the deep-copied tags.*/
  r->tags=*_tags;
  r->delivered_at=st->total_delivered;
  r->have=1;
}

static int check_record(const LinkRecord *r,int li,opus_uint32 serial,
 int channels,const char *title){
  if(r->li!=li){
    fprintf(stderr,"FAIL: li %d != %d\n",r->li,li);
    return 0;
  }
  if(r->serialno!=serial){
    fprintf(stderr,"FAIL: serial %u != %u\n",r->serialno,serial);
    return 0;
  }
  if(r->head.channel_count!=channels){
    fprintf(stderr,"FAIL: channels %d != %d\n",r->head.channel_count,channels);
    return 0;
  }
  if(r->head.mapping[0]!=0){
    fprintf(stderr,"FAIL: mapping[0] %d != 0\n",r->head.mapping[0]);
    return 0;
  }
  if(title_of(&r->tags)==NULL||strcmp(title_of(&r->tags),title)!=0){
    fprintf(stderr,"FAIL: title '%s' != '%s'\n",
     title_of(&r->tags)==NULL?"<null>":title_of(&r->tags),title);
    return 0;
  }
  return 1;
}

static void clear_records(CbState *st){
  int i;
  for(i=0;i<st->nrec;i++)opus_tags_clear(&st->rec[i].tags);
  st->nrec=0;
}

/*Read the whole file with op_read_float(), returning total per-channel
   samples and optionally verifying notification/delivery association.*/
static long read_all_float(OggOpusFile *of,CbState *st,int small_buf){
  float buf[8192];
  int   buf_values;
  long  total;
  int   prev_li;
  int   seen_li[16];
  int   nseen;
  int   k;
  buf_values=small_buf?3:(int)(sizeof(buf)/sizeof(*buf));
  total=0;
  prev_li=-1;
  nseen=0;
  for(;;){
    int li;
    int n;
    long before;
    li=-999;
    before=total;
    n=op_read_float(of,buf,buf_values,&li);
    if(n<0){
      fprintf(stderr,"FAIL: op_read_float error %d\n",n);
      exit(1);
    }
    if(n==0)break;
    total+=n;
    if(st!=NULL)st->total_delivered=total;
    if(li!=prev_li){
      /*A new link's PCM just arrived: the matching notification must have
         fired during this very call, before any of these samples were
         delivered (delivered_at == before).*/
      int found;
      found=0;
      if(st!=NULL){
        for(k=0;k<st->nrec;k++){
          if(st->rec[k].li==li){
            found=1;
            if(st->rec[k].delivered_at!=before){
              fprintf(stderr,"FAIL: link %d notified at %ld, not at %ld\n",
               li,st->rec[k].delivered_at,before);
              exit(1);
            }
          }
        }
      }
      if(st!=NULL&&!found){
        fprintf(stderr,"FAIL: got PCM for link %d with no notification\n",li);
        exit(1);
      }
      if(nseen<16)seen_li[nseen++]=li;
      prev_li=li;
    }
  }
  if(st!=NULL){
    if(st->nrec!=nseen){
      fprintf(stderr,"FAIL: %d notifications but %d links played\n",
       st->nrec,nseen);
      exit(1);
    }
    for(k=0;k<nseen;k++){
      if(st->rec[k].li!=seen_li[k]){
        fprintf(stderr,"FAIL: notification order mismatch at %d\n",k);
        exit(1);
      }
    }
  }
  return total;
}

/*Unseekable read-only FILE callbacks (forces the streaming path).*/
static int ro_read(void *_stream,unsigned char *_ptr,int _n){
  return (int)fread(_ptr,1,(size_t)_n,(FILE *)_stream);
}
static int ro_seek(void *_stream,opus_int64 _o,int _w){
  (void)_stream;(void)_o;(void)_w;
  return -1;
}
static opus_int64 ro_tell(void *_stream){
  (void)_stream;
  return -1;
}

int main(int argc,char **argv){
  const char *path;
  OggOpusFile *of;
  CbState      st;
  CbState      st2;
  int          ret;
  long         n_with_cb;
  int          k;
  if(argc!=2){
    fprintf(stderr,"usage: %s chained.opus\n",argv[0]);
    return 1;
  }
  path=argv[1];
  memset(&st,0,sizeof(st));
  memset(&st2,0,sizeof(st2));

  /*--- Test A: seekable, float API, normal buffer --------------------------*/
  of=op_open_file(path,&ret);
  if(of==NULL){
    fprintf(stderr,"FAIL: op_open_file: %d\n",ret);
    return 1;
  }
  if(op_link_count(of)!=3){
    fprintf(stderr,"FAIL: expected 3 links, got %d\n",op_link_count(of));
    return 1;
  }
  op_set_link_change_callback(of,link_change_cb,&st);
  n_with_cb=read_all_float(of,&st,0);
  if(st.nrec!=3){
    fprintf(stderr,"FAIL: expected 3 notifications, got %d\n",st.nrec);
    return 1;
  }
  if(!check_record(&st.rec[0],0,1001,1,"ONE")
   ||!check_record(&st.rec[1],1,2002,2,"TWO")
   ||!check_record(&st.rec[2],2,3003,1,"THREE"))return 1;
  /*Each link announced exactly once.*/
  for(k=1;k<st.nrec;k++){
    if(st.rec[k].li==st.rec[k-1].li){
      fprintf(stderr,"FAIL: duplicate notification for link %d\n",k);
      return 1;
    }
  }
  op_free(of);
  /*Requirement 1: delivered head/tags survive both the old link's release and
     op_free().*/
  for(k=0;k<st.nrec;k++){
    if(!check_record(&st.rec[k],k,(opus_uint32)(1001+1001*k),
     k==1?2:1,k==0?"ONE":k==1?"TWO":"THREE"))return 1;
  }
  printf("PASS A: seekable float, 3 ordered notifications, data independent\n");

  /*--- Test B: stereo filter path ------------------------------------------*/
  {
    opus_int16 pcm[5760];
    int prev_li;
    of=op_open_file(path,&ret);
    if(of==NULL){fprintf(stderr,"FAIL: reopen: %d\n",ret);return 1;}
    op_set_link_change_callback(of,link_change_cb,&st2);
    prev_li=-1;
    for(;;){
      int n;
      n=op_read_stereo(of,pcm,(int)(sizeof(pcm)/sizeof(*pcm)));
      if(n<0){fprintf(stderr,"FAIL: stereo read %d\n",n);return 1;}
      if(n==0)break;
      if(op_current_link(of)!=prev_li)prev_li=op_current_link(of);
    }
    if(st2.nrec!=3){
      fprintf(stderr,"FAIL: stereo path notifications=%d\n",st2.nrec);
      return 1;
    }
    if(!check_record(&st2.rec[0],0,1001,1,"ONE")
     ||!check_record(&st2.rec[1],1,2002,2,"TWO")
     ||!check_record(&st2.rec[2],2,3003,1,"THREE"))return 1;
    op_free(of);
    clear_records(&st2);
    printf("PASS B: stereo filter path notifies once per link\n");
  }

  /*--- Test C: unseekable streaming + tiny buffers -------------------------*/
  {
    FILE *fp;
    OpusFileCallbacks cb;
    CbState sst;
    long    total;
    memset(&sst,0,sizeof(sst));
    fp=fopen(path,"rb");
    if(fp==NULL){perror("fopen");return 1;}
    memset(&cb,0,sizeof(cb));
    cb.read=ro_read;
    cb.seek=ro_seek;
    cb.tell=ro_tell;
    cb.close=(op_close_func)fclose;
    of=op_open_callbacks(fp,&cb,NULL,0,&ret);
    if(of==NULL){fprintf(stderr,"FAIL: unseekable open: %d\n",ret);return 1;}
    if(op_seekable(of)){fprintf(stderr,"FAIL: expected unseekable\n");return 1;}
    op_set_link_change_callback(of,link_change_cb,&sst);
    /*3 floats forces the internal scratch-buffer/decoded-packet path.*/
    total=read_all_float(of,&sst,1);
    if(total<=0){fprintf(stderr,"FAIL: no streaming samples\n");return 1;}
    if(sst.nrec!=3){
      fprintf(stderr,"FAIL: streaming notifications=%d\n",sst.nrec);
      return 1;
    }
    if(!check_record(&sst.rec[0],0,1001,1,"ONE")
     ||!check_record(&sst.rec[1],1,2002,2,"TWO")
     ||!check_record(&sst.rec[2],2,3003,1,"THREE"))return 1;
    op_free(of);
    /*The streaming implementation freed each link's internal tags as soon as
       the next link began; the deep copies must still be intact afterwards.*/
    if(title_of(&sst.rec[0].tags)==NULL
     ||strcmp(title_of(&sst.rec[0].tags),"ONE")!=0
     ||title_of(&sst.rec[2].tags)==NULL
     ||strcmp(title_of(&sst.rec[2].tags),"THREE")!=0){
      fprintf(stderr,"FAIL: streaming copies invalidated by link release\n");
      return 1;
    }
    clear_records(&sst);
    printf("PASS C: unseekable streaming, tiny buffers, copies survive\n");
  }

  /*--- Test D: seek re-announcement semantics ------------------------------*/
  {
    ogg_int64_t total_dur;
    CbState sst;
    int before;
    memset(&sst,0,sizeof(sst));
    of=op_open_file(path,&ret);
    if(of==NULL){fprintf(stderr,"FAIL: seek reopen: %d\n",ret);return 1;}
    op_set_link_change_callback(of,link_change_cb,&sst);
    (void)read_all_float(of,&sst,0);
    if(sst.nrec!=3){fprintf(stderr,"FAIL: baseline nrec\n");return 1;}
    total_dur=op_pcm_total(of,-1);
    /*Seek into the last link: must re-announce link 2 on next delivery.*/
    ret=op_pcm_seek(of,total_dur-1920);
    if(ret<0){fprintf(stderr,"FAIL: seek to last link: %d\n",ret);return 1;}
    before=sst.nrec;
    {
      float tmp[4096];
      int li;
      do{
        li=-1;
        ret=op_read_float(of,tmp,(int)(sizeof(tmp)/sizeof(*tmp)),&li);
      }while(ret==OP_HOLE);
      if(ret<0){fprintf(stderr,"FAIL: post-seek read %d\n",ret);return 1;}
    }
    if(sst.nrec!=before+1||sst.rec[sst.nrec-1].li!=2){
      fprintf(stderr,"FAIL: cross-link seek did not re-announce link 2\n");
      return 1;
    }
    /*Seek back into link 0: must re-announce link 0.*/
    ret=op_pcm_seek(of,1920);
    if(ret<0){fprintf(stderr,"FAIL: seek to link 0: %d\n",ret);return 1;}
    before=sst.nrec;
    {
      float tmp[4096];
      int li;
      do{
        li=-1;
        ret=op_read_float(of,tmp,(int)(sizeof(tmp)/sizeof(*tmp)),&li);
      }while(ret==OP_HOLE);
      if(ret<0){fprintf(stderr,"FAIL: post-seek read 2: %d\n",ret);return 1;}
    }
    if(sst.nrec!=before+1||sst.rec[sst.nrec-1].li!=0){
      fprintf(stderr,"FAIL: seek back did not re-announce link 0\n");
      return 1;
    }
    /*Seek within the same link: no new notification.*/
    ret=op_pcm_seek(of,2880);
    if(ret<0){fprintf(stderr,"FAIL: same-link seek: %d\n",ret);return 1;}
    before=sst.nrec;
    {
      float tmp[4096];
      int li;
      do{
        li=-1;
        ret=op_read_float(of,tmp,(int)(sizeof(tmp)/sizeof(*tmp)),&li);
      }while(ret==OP_HOLE);
      if(ret<0){fprintf(stderr,"FAIL: same-link read: %d\n",ret);return 1;}
    }
    if(sst.nrec!=before){
      fprintf(stderr,"FAIL: same-link seek produced a notification\n");
      return 1;
    }
    op_free(of);
    clear_records(&sst);
    printf("PASS D: cross-link seeks re-announce, same-link seek does not\n");
  }

  /*--- Test E: notifications never change PCM; no-callback baseline --------*/
  {
    enum { CHUNK = 4096 };
    float ba[CHUNK];
    float bb[CHUNK];
    OggOpusFile *ofa;
    OggOpusFile *ofb;
    long total_a;
    long total_b;
    int  chunk;
    ofa=op_open_file(path,&ret);
    if(ofa==NULL){fprintf(stderr,"FAIL: baseline open\n");return 1;}
    ofb=op_open_file(path,&ret);
    if(ofb==NULL){fprintf(stderr,"FAIL: callback open\n");return 1;}
    /*ofb has a callback, ofa has none.*/
    op_set_link_change_callback(ofb,link_change_cb,&st2);
    total_a=total_b=0;
    chunk=0;
    for(;;){
      int na;
      int nb;
      int la;
      int lb;
      int ca;
      int cb;
      la=lb=-1;
      na=op_read_float(ofa,ba,CHUNK,&la);
      nb=op_read_float(ofb,bb,CHUNK,&lb);
      if(na<0||nb<0){
        fprintf(stderr,"FAIL: baseline read %d/%d\n",na,nb);
        return 1;
      }
      if(na!=nb||la!=lb){
        fprintf(stderr,"FAIL: chunk %d differs n=%d/%d li=%d/%d\n",
         chunk,na,nb,la,lb);
        return 1;
      }
      if(na==0)break;
      ca=op_channel_count(ofa,la);
      cb=op_channel_count(ofb,lb);
      if(ca!=cb||memcmp(ba,bb,(size_t)na*ca*sizeof(float))!=0){
        fprintf(stderr,"FAIL: PCM bytes differ at chunk %d\n",chunk);
        return 1;
      }
      total_a+=na;
      total_b+=nb;
      chunk++;
    }
    op_free(ofa);
    op_free(ofb);
    if(total_a!=n_with_cb||total_b!=n_with_cb){
      fprintf(stderr,"FAIL: totals %ld/%ld vs %ld\n",
       total_a,total_b,n_with_cb);
      return 1;
    }
    clear_records(&st2);
    printf("PASS E: callback changes no PCM (bit-identical) or errors\n");
  }

  clear_records(&st);
  printf("ALL TESTS PASSED\n");
  return 0;
}
