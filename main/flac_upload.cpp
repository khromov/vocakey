#include "flac_upload.h"

#include <cstring>
#include <new>

#include "micro_flac/flac_encoder.h"

using micro_flac::FLACEncoder;
using micro_flac::FLACEncoderOptions;
using micro_flac::PcmFormat;

namespace {

/* The library's settings (flac_upload.h says what they cost and buy) */
FLACEncoderOptions options()
{
    FLACEncoderOptions o;
    o.block_size               = FLAC_UPLOAD_BLOCK;
    o.lpc                      = FLAC_UPLOAD_LPC_ORDER > 0;
    o.max_lpc_order            = FLAC_UPLOAD_LPC_ORDER > 0 ? FLAC_UPLOAD_LPC_ORDER : 8;
    o.max_rice_partition_order = FLAC_UPLOAD_RICE_ORDER;
    return o;
}

struct Stream {
    FLACEncoder enc;
    uint32_t total, done;
    explicit Stream(uint32_t rate) : enc(PcmFormat{rate, 1, 16}, options()), total(0), done(0) {}
};

Stream *at(void *state)
{
    const uintptr_t p = reinterpret_cast<uintptr_t>(state);
    return reinterpret_cast<Stream *>((p + alignof(Stream) - 1) & ~(uintptr_t)(alignof(Stream) - 1));
}

}  // namespace

extern "C" size_t flac_upload_state_size(void) { return sizeof(Stream) + alignof(Stream) - 1; }

extern "C" bool flac_upload_begin(void *state, uint32_t rate, uint32_t total, uint8_t header[FLAC_UPLOAD_HEADER])
{
    if (state == nullptr || header == nullptr || total < 16) {
        return false;
    }
    Stream *s = new (at(state)) Stream(rate);  // never allocates; the object is the state
    s->total  = total;
    size_t written = 0;
    if (s->enc.get_max_output_bytes() > FLAC_UPLOAD_FRAME_CAP ||
        s->enc.write_header(header, FLAC_UPLOAD_HEADER, written) != micro_flac::FLAC_ENCODER_SUCCESS ||
        written != FLAC_UPLOAD_HEADER) {
        return false;
    }
    /* The sample count, 36 bits from bit 4 of byte 21 (RFC 9639, 8.2): known
     * now, so said now. The frame sizes stay "unknown", as the RFC allows. */
    header[21] &= 0xF0;  // the count's top 4 bits: a recording is under 2^32 samples
    header[22] = (uint8_t)(total >> 24);
    header[23] = (uint8_t)(total >> 16);
    header[24] = (uint8_t)(total >> 8);
    header[25] = (uint8_t)total;
    return true;
}

extern "C" size_t flac_upload_frame(void *state, const int16_t *pcm, uint8_t *out, size_t cap)
{
    Stream *s = at(state);
    if (s->done >= s->total || pcm == nullptr || out == nullptr || cap < FLAC_UPLOAD_FRAME_CAP) {
        return 0;
    }
    const uint8_t *in  = reinterpret_cast<const uint8_t *>(pcm + s->done);
    const size_t left  = (size_t)(s->total - s->done) * sizeof(int16_t);
    size_t consumed = 0, written = 0;
    micro_flac::FLACEncoderResult r = s->enc.encode(in, left, out, cap, consumed, written);
    if (r == micro_flac::FLAC_ENCODER_NEED_MORE_DATA) {
        /* Less than a block left: the last frame, and the stream's end */
        r        = s->enc.finish(in, left, out, cap, written);
        consumed = left;
    }
    if (r != micro_flac::FLAC_ENCODER_SUCCESS || written == 0) {
        return 0;
    }
    s->done += (uint32_t)(consumed / sizeof(int16_t));
    return written;
}

extern "C" uint32_t flac_upload_left(const void *state)
{
    const Stream *s = at(const_cast<void *>(state));
    return s->total - s->done;
}
