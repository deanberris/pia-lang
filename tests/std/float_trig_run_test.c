// Runs Pia.Float.Trig's sin and cos, compiled by piac --emit=obj, against
// libm's double sin and cos across [-65536, 65536], a dense sweep of
// [-20, 20], and every RoPE angle of stories260K and stories15M.

#include <math.h>
#include <stdio.h>

#if defined(__APPLE__)
#define PIA_SIN "_pia$Pia$Float$Trig$sin"
#define PIA_COS "_pia$Pia$Float$Trig$cos"
#else
#define PIA_SIN "pia$Pia$Float$Trig$sin"
#define PIA_COS "pia$Pia$Float$Trig$cos"
#endif

float pia_sin(float x) __asm__(PIA_SIN);
float pia_cos(float x) __asm__(PIA_COS);

static int check_point(float x, double *worst_s, double *worst_c) {
  float gs = pia_sin(x);
  float gc = pia_cos(x);
  double ws = sin((double)x);
  double wc = cos((double)x);
  int fail = 0;
  if (!(gs >= -1.0f && gs <= 1.0f)) {
    printf("sin(%g) = %g outside [-1, 1]\n", x, gs);
    fail = 1;
  }
  if (!(gc >= -1.0f && gc <= 1.0f)) {
    printf("cos(%g) = %g outside [-1, 1]\n", x, gc);
    fail = 1;
  }
  double es = fabs((double)gs - ws);
  double ec = fabs((double)gc - wc);
  if (es > *worst_s) *worst_s = es;
  if (ec > *worst_c) *worst_c = ec;
  if (es > 1e-7) {
    printf("sin(%g): got %g, want %.10g (err %g)\n", x, gs, ws, es);
    fail = 1;
  }
  if (ec > 1e-7) {
    printf("cos(%g): got %g, want %.10g (err %g)\n", x, gc, wc, ec);
    fail = 1;
  }
  return fail;
}

int main(void) {
  double worst_s = 0.0, worst_c = 0.0;
  int fails = 0;

  // Dense sweep on [-20, 20].
  for (int i = -20000; i <= 20000; i++) {
    fails += check_point((float)i * 0.001f, &worst_s, &worst_c);
  }
  // Wide sweep on [-65536, 65536].
  for (int i = -65536; i <= 65536; i += 7) {
    fails += check_point((float)i, &worst_s, &worst_c);
    if (i < 65536) fails += check_point((float)i + 0.37f, &worst_s, &worst_c);
  }
  // Exact RoPE angles for stories260K (seq_len=512, head=8) and stories15M (seq_len=256, head=48).
  for (int pos = 0; pos < 512; pos++) {
    for (int i = 0; i < 8; i += 2) {
      float freq = 1.0f / powf(10000.0f, (float)i / 8.0f);
      fails += check_point((float)pos * freq, &worst_s, &worst_c);
    }
  }
  for (int pos = 0; pos < 256; pos++) {
    for (int i = 0; i < 48; i += 2) {
      float freq = 1.0f / powf(10000.0f, (float)i / 48.0f);
      fails += check_point((float)pos * freq, &worst_s, &worst_c);
    }
  }

  printf("worst |sin err| = %g, worst |cos err| = %g\n", worst_s, worst_c);
  return fails != 0;
}
