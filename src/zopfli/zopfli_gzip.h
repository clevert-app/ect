#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
// Compress data buffer, no streaming.
int ZopfliBuffer(const uint8_t *in_buf, size_t in_size, uint8_t **out_buf, size_t *out_size,
                 unsigned mode, unsigned mt_block);
// Read from `read` function, write gzip stream to `fd_out`.
// Function `read` should return the read count, 0 at EOF, negative on error.
int ZopfliGzipStream(const std::function<int(uint8_t *, unsigned int)> &read, FILE *fd_out,
                     unsigned mode, unsigned mt_block);
