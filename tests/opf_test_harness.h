/********************************************************************
 *                                                                  *
 * Minimal unit-test harness for the libopusfile decode-callback    *
 * tests. Kept dependency-free on purpose: the suite builds with a  *
 * plain C compiler against the installed libogg/libopus and the    *
 * just-built libopusfile.                                          *
 *                                                                  *
 ********************************************************************/
#if !defined(OPF_TEST_HARNESS_H)
#define OPF_TEST_HARNESS_H (1)

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <opusfile.h>

/*Relative tolerance shared by energy/level comparisons (2%). Coding noise
   is far below this, while factor-of-two gain errors exceed it by ~50x.*/
#define OPF_ENERGY_TOL (0.02f)

/*A test function. Returns 0 on success; any failure is already recorded
   through the CHECK_* macros and aborts the current test.*/
typedef void (*OpfTestFunc)(void);

void opf_register_test(const char *_name,OpfTestFunc _func);

/*Record a failed check. Prints once per failed expression and marks the
   current test failed; the test then aborts via longjmp.*/
void opf_fail_impl(const char *_file,int _line,const char *_expr);

/*Floating-point comparison with a relative tolerance expressed as a fraction
   (e.g. 0.02 == 2%). Absolute floor keeps comparisons near zero meaningful.*/
int opf_float_close(float _a,float _b,float _rel_tol,float _abs_tol);

/*RMS level of an interleaved buffer, per channel index _ci.*/
double opf_rms(const float *_pcm,int _nsamples,int _nchannels,int _ci);

double opf_rms_short(const opus_int16 *_pcm,int _nsamples,
 int _nchannels,int _ci);

/*Peak absolute sample.*/
float opf_peak_float(const float *_pcm,int _nvalues);

int opf_peak_short_abs(const opus_int16 *_pcm,int _nvalues);

#define OPF_TEST(_name)                                                        \
  static void _name(void);                                                     \
  static void opf_register_##_name(void)                                       \
    __attribute__((constructor));                                              \
  static void opf_register_##_name(void){                                      \
    opf_register_test(#_name,_name);                                           \
  }                                                                            \
  static void _name(void)

#define CHECK(_cond)                                                           \
  do{                                                                          \
    if(!(_cond))opf_fail_impl(__FILE__,__LINE__,#_cond);                       \
  }while(0)

#define CHECK_EQ_INT(_actual,_expected)                                        \
  do{                                                                          \
    long opf_actual_=(long)(_actual);                                          \
    long opf_expected_=(long)(_expected);                                      \
    if(opf_actual_!=opf_expected_){                                            \
      char opf_msg_[256];                                                      \
      snprintf(opf_msg_,sizeof(opf_msg_),                                      \
       "%s == %s (got %ld, want %ld)",#_actual,#_expected,                    \
       opf_actual_,opf_expected_);                                             \
      opf_fail_impl(__FILE__,__LINE__,opf_msg_);                              \
    }                                                                          \
  }while(0)

#define CHECK_CLOSE(_actual,_expected,_rel_tol)                                \
  do{                                                                          \
    if(!opf_float_close((float)(_actual),(float)(_expected),                   \
     (float)(_rel_tol),1e-7f)){                                                \
      char opf_msg_[256];                                                      \
      snprintf(opf_msg_,sizeof(opf_msg_),                                      \
       "%s ~= %s (got %.9g, want %.9g, rel tol %g)",                          \
       #_actual,#_expected,(double)(float)(_actual),                           \
       (double)(float)(_expected),(double)(float)(_rel_tol));                  \
      opf_fail_impl(__FILE__,__LINE__,opf_msg_);                              \
    }                                                                          \
  }while(0)

#endif
