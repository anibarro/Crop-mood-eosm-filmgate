/*
 * What the clip index says about the size of a block, without touching the card: the distance to the
 * next block in the same file.  Lets the reader fetch a frame and its header in one read, and size its
 * buffers for the clip's largest frame.
 */

#ifndef _mlp_index_h_
#define _mlp_index_h_

/* the index is sorted by time; blocks next to each other in the file are close to each other in it */
#define MLPX_WINDOW 48

/* bytes from block pos to the next one, never less than the block; 0 if unknown.  file_end: size of its file */
static uint32_t mlpx_room(const mlv_xref_t *x, uint32_t n, uint32_t pos, uint64_t file_end)
{
    uint64_t at = x[pos].frameOffset, next = file_end;
    uint32_t a = pos > MLPX_WINDOW ? pos - MLPX_WINDOW : 0;
    uint32_t b = n - pos > MLPX_WINDOW ? pos + MLPX_WINDOW + 1 : n;
    for (uint32_t i = a; i < b; i++)
    {
        if (x[i].fileNumber == x[pos].fileNumber && x[i].frameOffset > at && x[i].frameOffset < next)
            next = x[i].frameOffset;
    }
    if (next <= at || next - at > 0x7FFFFFFF) return 0;
    return (uint32_t)(next - at);
}

/* the largest video block, at most limit; limit if any is unknown */
static uint32_t mlpx_largest(const mlv_xref_t *x, uint32_t n, const uint64_t *file_end, uint32_t files, uint32_t limit)
{
    uint32_t most = 0;
    for (uint32_t i = 0; i < n; i++)
    {
        if (x[i].frameType != MLV_FRAME_VIDF) continue;
        uint32_t room = x[i].fileNumber < files ? mlpx_room(x, n, i, file_end[x[i].fileNumber]) : 0;
        if (!room || room >= limit) return limit;
        if (room > most) most = room;
    }
    return most ? most : limit;
}

#endif
