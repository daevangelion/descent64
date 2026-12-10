/* SPDX-License-Identifier: MIT */
#ifndef D64_IO_H
#define D64_IO_H

#include <stdint.h>

enum {
    D64_IO_IDLE = 0,
    D64_IO_QUEUED = 1,
    D64_IO_ACTIVE = 2,
    D64_IO_DONE = 3,
    D64_IO_FAILED = 4
};

enum {
    D64_IO_SUBMIT_INVALID = -1,
    D64_IO_SUBMIT_BUSY = -2
};

typedef struct {
    uint8_t *dst;
    uint32_t offset;
    uint32_t size;
    uint32_t done;
    int state;
} d64_io_req_t;

void d64_io_init(uint32_t cart_size);
int d64_io_submit(d64_io_req_t *req);
void d64_io_frame(void);
void d64_io_pump(void);
int d64_io_read_sync(void *dst, uint32_t offset, uint32_t size);
uint32_t d64_io_frame_bytes(void);
uint32_t d64_io_pending(void);

#endif
