/********************************************************************
 *                                                                  *
 * Minimal unit-test harness for the libopusfile decode-callback    *
 * tests.                                                           *
 *                                                                  *
 ********************************************************************/
#include "opf_test_harness.h"

#include <setjmp.h>

#define OPF_MAX_TESTS 64

typedef struct OpfTestEntry{
  const char *name;
  OpfTestFunc func;
} OpfTestEntry;

static OpfTestEntry opf_tests[OPF_MAX_TESTS];
static int          opf_ntests;
static jmp_buf      opf_fail_jmp;
static int          opf_current_failed;
static int          opf_failures_total;

void opf_register_test(const char *_name,OpfTestFunc _func){
  if(opf_ntests>=OPF_MAX_TESTS){
    fprintf(stderr,"too many tests; raise OPF_MAX_TESTS\n");
    abort();
  }
  opf_tests[opf_ntests].name=_name;
  opf_tests[opf_ntests].func=_func;
  opf_ntests++;
}

void opf_fail_impl(const char *_file,int _line,const char *_expr){
  fprintf(stderr,"    FAIL %s:%d: %s\n",_file,_line,_expr);
  opf_current_failed=1;
  longjmp(opf_fail_jmp,1);
}

int opf_float_close(float _a,float _b,float _rel_tol,float _abs_tol){
  float diff;
  float scale;
  if(_a==_b)return 1;
  diff=fabsf(_a-_b);
  if(diff<=_abs_tol)return 1;
  scale=fmaxf(fabsf(_a),fabsf(_b));
  return diff<=_rel_tol*scale;
}

double opf_rms(const float *_pcm,int _nsamples,int _nchannels,int _ci){
  double acc;
  int    i;
  acc=0.0;
  for(i=0;i<_nsamples;i++){
    double v=(double)_pcm[i*_nchannels+_ci];
    acc+=v*v;
  }
  return sqrt(acc/_nsamples);
}

double opf_rms_short(const opus_int16 *_pcm,int _nsamples,
 int _nchannels,int _ci){
  double acc;
  int    i;
  acc=0.0;
  for(i=0;i<_nsamples;i++){
    double v=(double)_pcm[i*_nchannels+_ci];
    acc+=v*v;
  }
  return sqrt(acc/_nsamples);
}

float opf_peak_float(const float *_pcm,int _nvalues){
  float peak;
  int   i;
  peak=0.0f;
  for(i=0;i<_nvalues;i++){
    float a;
    a=fabsf(_pcm[i]);
    if(a>peak)peak=a;
  }
  return peak;
}

int opf_peak_short_abs(const opus_int16 *_pcm,int _nvalues){
  int peak;
  int i;
  peak=0;
  for(i=0;i<_nvalues;i++){
    int v;
    v=(int)abs((int)_pcm[i]);
    if(v>peak)peak=v;
  }
  return peak;
}

int main(int _argc,char **_argv){
  volatile int i;
  const char *filter;
  volatile int run;
  volatile int passed;
  (void)_argc;
  filter=_argc>1?_argv[1]:NULL;
  run=0;
  passed=0;
  opf_failures_total=0;
  for(i=0;i<opf_ntests;i++){
    if(filter!=NULL&&strstr(opf_tests[i].name,filter)==NULL)continue;
    run++;
    opf_current_failed=0;
    printf("[ RUN      ] %s\n",opf_tests[i].name);
    if(setjmp(opf_fail_jmp)==0)(*opf_tests[i].func)();
    if(opf_current_failed){
      printf("[  FAILED  ] %s\n",opf_tests[i].name);
      opf_failures_total++;
    }
    else{
      printf("[       OK ] %s\n",opf_tests[i].name);
      passed++;
    }
  }
  printf("=== %d/%d tests passed",passed,run);
  if(filter!=NULL)printf(" (filter: %s)",filter);
  printf(" ===\n");
  return opf_failures_total==0?0:1;
}
