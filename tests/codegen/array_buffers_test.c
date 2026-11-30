// Runs array_buffers.pia, compiled by piac --emit=obj: buffers of fixed
// arrays are blocks of rows in C's layout, `uint32_t (*)[4]` and a count of
// rows, and a slice of records with an array field is a buffer per field.

#include <stdint.h>
#include <stdio.h>
uint64_t total(uint32_t (*s)[4], int64_t n);
void put(uint32_t (*s)[4], int64_t n, uint64_t i, uint32_t v);
uint32_t tail_first(uint32_t (*s)[4], int64_t n);
void swap(uint32_t (*s)[4], int64_t n);
uint32_t pick(uint8_t *tag, int64_t n, uint32_t (*w)[4]);
int main(void) {
  uint32_t s[3][4] = {{1,2,3,4},{5,6,7,8},{9,10,11,12}};
  int bad = 0;
  if (total(s, 3) != 78) { printf("total %lu\n", (unsigned long)total(s,3)); bad = 1; }
  put(s, 3, 1, 100);
  if (s[1][0] != 100 || s[1][2] != 7 || s[1][3] != 100 || s[0][0] != 1 || s[2][0] != 9) { printf("put\n"); bad = 1; }
  if (tail_first(s, 3) != 100) { printf("tail\n"); bad = 1; }
  swap(s, 2);
  if (s[0][0] != 100 || s[1][0] != 1 || s[1][3] != 4) { printf("swap %u %u\n", s[0][0], s[1][0]); bad = 1; }
  uint8_t tags[2] = {0, 1};
  uint32_t words[2][4] = {{1, 2, 3, 4}, {5, 6, 7, 8}};
  if (pick(tags, 2, words) != 8) { printf("pick %u\n", pick(tags, 2, words)); bad = 1; }
  tags[1] = 0;
  if (pick(tags, 2, words) != 5) { printf("pick\n"); bad = 1; }
  return bad;
}
