#include "zopfli_gzip.h"
#include "deflate.h"
#include "util.h"
#include "zlib.h"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

int ZopfliBuffer(const uint8_t *in_buf, size_t in_size, uint8_t **out_buf, size_t *out_size,
                 unsigned mode, unsigned mt_block) {
  // mode / 10000 is extra iter, mode % 10000 is compression level
  if (mode % 10000 < 2)
    exit(1);
  ZopfliOptions options;
  ZopfliInitOptions(&options, mode, mt_block, 0);
  unsigned char bp = 0;
  ZopfliDeflate(&options, 1, in_buf, in_size, &bp, out_buf, out_size);
  return 0;
}

int ZopfliGzipStream(const std::function<int(uint8_t *, unsigned int)> &read, FILE *fd_out,
                     unsigned mode, unsigned mt_block) {
  ZopfliOptions options;
  ZopfliInitOptions(&options, mode, mt_block, 0);
  const uint8_t header[] = {31, 139, 8, 0, 0, 0, 0, 0, 2, 3};
  if (fwrite(header, 1, sizeof(header), fd_out) != sizeof(header))
    return 1;

  const unsigned blocksize = ZOPFLI_MASTER_BLOCK_SIZE / (options.numiterations == 1 ? 5 : 1);
  std::vector<uint8_t> in(ZOPFLI_WINDOW_SIZE + blocksize + 1 + 16);
  size_t history = 0, outsize = 0;
  unsigned size = 0;
  uint8_t *out = nullptr;
  uint8_t bp = 0, costmodelnotinited = 1;
  uint32_t crc = 0, total = 0;
  for (;;) {
    // One byte of lookahead distinguishes a full final block from a non-final one.
    int n = read(in.data() + history + size, blocksize + 1 - size);
    if (n < 0)
      break;
    size += n;
    bool final = n == 0;
    if (!final && size <= blocksize)
      continue;
    if (!final)
      size = blocksize;
    crc = crc32(crc, in.data() + history, size);
    total += size;
    if (size) {
      ZopfliDeflatePart(&options, final, in.data(), history, history + size, &bp, &out, &outsize,
                        &costmodelnotinited);
    } else {
      ZopfliDeflate(&options, 1, in.data(), 0, &bp, &out, &outsize);
    }
    size_t written = outsize - (!final && bp != 0);
    if (fwrite(out, 1, written, fd_out) != written)
      break;
    if (final) {
      free(out);
      uint8_t trailer[8];
      for (unsigned i = 0; i < 4; i++) {
        trailer[i] = crc >> (i * 8);
        trailer[i + 4] = total >> (i * 8);
      }
      return fwrite(trailer, 1, sizeof(trailer), fd_out) != sizeof(trailer) || fflush(fd_out) != 0;
    }
    if (bp)
      out[0] = out[outsize - 1];
    outsize = bp != 0;
    size_t end = history + size;
    history = ZOPFLI_WINDOW_SIZE; // every non-final block exceeds the window
    memmove(in.data(), in.data() + end - history, history + 1);
    size = 1;
  }
  free(out);
  return 1;
}
