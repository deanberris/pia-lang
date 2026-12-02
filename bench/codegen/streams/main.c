// The stream delineation benchmark: the hydrology of docs/streams.pia.md and
// docs/sediment.pia.md on a real SRTM tile, as examples/streams/srtm.c runs
// it, without the pictures or the parallel runs, so it builds on Linux and
// its instruction count is the same from run to run.
//
//   streams_pia tile.hgt rounds
//
// Each round fills the sinks, takes the D8 directions, drains one unit of
// rain from every cell, finds the stream cells, and moves sediment for four
// steps. It prints what the last round found.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "examples/streams/pia_streams.h"

enum { HEIGHTS = 65536 };

int main(int argc, char **argv) {
  if (argc != 3) {
    fprintf(stderr, "usage: streams_pia tile.hgt rounds\n");
    return 2;
  }
  FILE *f = fopen(argv[1], "rb");
  if (!f) {
    perror(argv[1]);
    return 1;
  }
  fseek(f, 0, SEEK_END);
  long bytes = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *raw = malloc((size_t)bytes);
  if (fread(raw, 1, (size_t)bytes, f) != (size_t)bytes) {
    fclose(f);
    return 1;
  }
  fclose(f);
  uint64_t n = (uint64_t)bytes / 2;
  uint16_t *dem = malloc(n * sizeof *dem);
  uint64_t w = load_hgt(raw, (uint64_t)bytes, dem, n);
  if (w == 0)
    return 1;
  int rounds = atoi(argv[2]);

  uint16_t *fill = malloc(n * 2), *owner = malloc(n * 2);
  uint64_t *parent = malloc(n * 8), *rank = malloc(n * 8), *link = malloc(n * 8);
  uint64_t *head = malloc(HEIGHTS * 8);
  uint64_t *down = malloc(n * 8), *basin = malloc(n * 8);
  uint64_t *order = malloc(n * 8), *pos = malloc(n * 8);
  uint32_t *acc = malloc(n * 4), *rain = malloc(n * 4), *pend = malloc(n * 4);
  uint32_t *cnt = malloc(HEIGHTS * 4);
  uint64_t *first = malloc(HEIGHTS * 8), *next = malloc(HEIGHTS * 8),
           *last = malloc(HEIGHTS * 8);
  uint8_t *rgb = malloc(3 * n);
  uint32_t *bed = malloc(n * 4), *load = malloc(n * 4), *in = malloc(n * 4),
           *flux = malloc(n * 4);
  uint32_t threshold = (uint32_t)(n / 1000 > 8 ? n / 1000 : 8);

  uint64_t unreached = 0, outlets = 0, drained = 0, streams = 0, gone = 0;
  for (int r = 0; r < rounds; ++r) {
    unreached = fill_sinks(dem, n, w, fill, n, parent, n, rank, n, link, n,
                           head, HEIGHTS);
    directions(fill, n, w, down, n);
    rain_uniform(1, rain, n);
    drainage(fill, n, down, n, acc, n, basin, n, rain, n, pend, n, order, n,
             pos, n, cnt, HEIGHTS, first, HEIGHTS, next, HEIGHTS, last,
             HEIGHTS, owner, n);
    outlets = drained = 0;
    for (uint64_t i = 0; i < n; ++i)
      if (down[i] == i)
        ++outlets, drained += acc[i];
    streams = render(dem, n, fill, n, acc, n, basin, n, threshold, rgb, 3 * n);
    for (uint64_t i = 0; i < n; ++i)
      bed[i] = 100;
    gone = sediment(fill, n, down, n, acc, n, 4, bed, n, load, n, in, n, flux,
                    n, order, n, pos, n, cnt, HEIGHTS, first, HEIGHTS, next,
                    HEIGHTS, last, HEIGHTS, owner, n);
  }
  printf("%llu unreached, %llu outlets drain %llu cells, %llu stream cells, "
         "%llu sediment out",
         (unsigned long long)unreached, (unsigned long long)outlets,
         (unsigned long long)drained, (unsigned long long)streams,
         (unsigned long long)gone);
  return 0;
}
