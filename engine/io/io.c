/* SPDX-License-Identifier: MIT */
/* Asynchronous 4 KiB piece PI DMA scheduler (ported from MIT tr64/ac3n64). */
#include <string.h>
#include "d64/io.h"
#include "d64/limits.h"
#include "engine/core/sys.h"

static d64_io_req_t *queue[D64_IO_REQUESTS];
static unsigned head, count;
static uint32_t cart_bytes, frame_bytes, inflight;

void d64_io_init(uint32_t size)
{
    if (size > D64_CART_BYTES)
        sys_error("io: cart exceeds 64 MiB");
    memset(queue, 0, sizeof(queue));
    head = 0;
    count = 0;
    cart_bytes = size;
    frame_bytes = 0;
    inflight = 0;
}

int d64_io_submit(d64_io_req_t *r)
{
    if (!r || !r->dst || !r->size || r->size > cart_bytes ||
        r->offset > cart_bytes - r->size ||
        ((uintptr_t)r->dst & 15u) || (r->offset & 1u) || (r->size & 1u))
        return D64_IO_SUBMIT_INVALID;
    for (unsigned i = 0; i < count; ++i) {
        if (queue[(head + i) % D64_IO_REQUESTS] == r)
            return D64_IO_SUBMIT_INVALID;
    }
    if (count == D64_IO_REQUESTS)
        return D64_IO_SUBMIT_BUSY;
    r->done = 0;
    r->state = D64_IO_QUEUED;
    queue[(head + count++) % D64_IO_REQUESTS] = r;
    return 0;
}

void d64_io_frame(void)
{
    frame_bytes = 0;
}

void d64_io_pump(void)
{
    d64_io_req_t *r;
    uint32_t n;
    int result;

    if (!count)
        return;
    r = queue[head];
    if (inflight) {
        result = sys_read_poll();
        if (!result)
            return;
        if (result < 0) {
            r->state = D64_IO_FAILED;
        } else {
            r->done += inflight;
            r->state = (r->done == r->size) ? D64_IO_DONE : D64_IO_QUEUED;
        }
        inflight = 0;
        if (r->state == D64_IO_DONE || r->state == D64_IO_FAILED) {
            queue[head] = NULL;
            head = (head + 1u) % D64_IO_REQUESTS;
            --count;
            return;
        }
    }
    if (frame_bytes >= D64_IO_FRAME)
        return;
    n = r->size - r->done;
    if (n > D64_IO_PIECE)
        n = D64_IO_PIECE;
    if (n > D64_IO_FRAME - frame_bytes)
        n = D64_IO_FRAME - frame_bytes;
    if (sys_read_start(r->dst + r->done, r->offset + r->done, n)) {
        r->state = D64_IO_FAILED;
        queue[head] = NULL;
        head = (head + 1u) % D64_IO_REQUESTS;
        --count;
        return;
    }
    r->state = D64_IO_ACTIVE;
    inflight = n;
    frame_bytes += n;
}

/* Synchronous unthrottled DMA read used during boot / level load transitions. */
int d64_io_read_sync(void *dst, uint32_t offset, uint32_t size)
{
    uint8_t *out = (uint8_t *)dst;
    uint32_t done = 0;

    if (!dst || !size || size > cart_bytes || offset > cart_bytes - size ||
        ((uintptr_t)dst & 15u) || (offset & 1u) || (size & 1u))
        return -1;
    if (count || inflight)
        sys_error("io: sync read while async queue busy");

    while (done < size) {
        uint32_t chunk = size - done;
        if (chunk > D64_IO_PIECE)
            chunk = D64_IO_PIECE;
        if (sys_read_start(out + done, offset + done, chunk))
            return -1;
        for (;;) {
            int res = sys_read_poll();
            if (res < 0)
                return -1;
            if (res > 0)
                break;
        }
        done += chunk;
    }
    return 0;
}

uint32_t d64_io_frame_bytes(void)
{
    return frame_bytes;
}

uint32_t d64_io_pending(void)
{
    return count;
}
