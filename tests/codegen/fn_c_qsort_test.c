/* Runs fn_c_qsort.pia: C's qsort over a Pia comparator, C calling a
   comparator Pia returns, and Pia calling one C returns (ADR 0071). */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>

typedef int32_t (*order)(const int32_t *, const int32_t *);
void sort(int32_t *xs, size_t n);
order ascending(uint8_t k);
bool less_c(const int32_t *a, const int32_t *b);

static int32_t descending(const int32_t *a, const int32_t *b) {
  return *a > *b ? -1 : *a < *b ? 1 : 0;
}
order c_order(uint8_t k) { (void)k; return descending; }

int main(void) {
  int32_t xs[] = {5, -3, 9, 0, 2, -3, 7};
  size_t n = sizeof xs / sizeof xs[0];
  sort(xs, n);
  for (size_t i = 1; i < n; ++i)
    if (xs[i - 1] > xs[i]) { printf("not sorted at %zu\n", i); return 1; }
  if (xs[0] != -3 || xs[6] != 9) { printf("wrong ends\n"); return 2; }
  order f = ascending(0);
  int32_t a = 4, b = 8;
  if (f(&a, &b) != -1 || f(&b, &a) != 1 || f(&a, &a) != 0) { printf("bad order\n"); return 3; }
  if (less_c(&a, &b) || !less_c(&b, &a)) { printf("bad less_c\n"); return 4; }
  printf("fn_c_qsort: all passed\n");
  return 0;
}
