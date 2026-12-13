// H9 -- the FFmpeg functions the model calls, in the slim engine
// (headless/CMakeLists.txt, CUTMACHINE_SLIM), which links none of FFmpeg's
// libraries: it reads no picture and no sound, and serves only the tools that
// need none (the "slim" profile). Each answers what FFmpeg answers when it
// cannot: no context opens, no frame is allocated, every call that returns a
// code returns AVERROR(ENOSYS), and av_strerror says why. A tool outside the
// profile that reaches one therefore fails as it would on a file FFmpeg
// cannot open, instead of reading anything.
//
// Written against FFmpeg's own headers, so that the compiler checks every
// signature against the version the model is built with: the two calls the
// model chooses by version are chosen here the same way.
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
#include <libavutil/parseutils.h>
#include <libavutil/pixdesc.h>
#include <libavutil/sha.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

// The model reads it into AV_ERROR_MAX_STRING_SIZE (64) bytes: a longer
// sentence came out cut ("... it reads no picture or").
static const char kNotLinked[] = "the slim engine links no FFmpeg";
_Static_assert(sizeof(kNotLinked) <= AV_ERROR_MAX_STRING_SIZE,
               "av_strerror's message fits the buffer the model gives it");

// libavutil

int av_strerror(int errnum, char* errbuf, size_t errbuf_size) {
    (void)errnum;
    if (errbuf != NULL && errbuf_size > 0) {
        strncpy(errbuf, kNotLinked, errbuf_size - 1);
        errbuf[errbuf_size - 1] = '\0';
    }
    return 0;
}

void av_log_set_level(int level) { (void)level; }

void av_free(void* ptr) { (void)ptr; }

AVDictionaryEntry* av_dict_get(const AVDictionary* m, const char* key,
                               const AVDictionaryEntry* prev, int flags) {
    (void)m;
    (void)key;
    (void)prev;
    (void)flags;
    return NULL;
}

// Exact, as FFmpeg's: a * bq / cq in 128 bits, rounded as `rnd` says. No
// failure to answer here, and a caller may scale a time it already has.
int64_t av_rescale_q_rnd(int64_t a, AVRational bq, AVRational cq,
                         enum AVRounding rnd) {
    if ((rnd & AV_ROUND_PASS_MINMAX) && (a == INT64_MIN || a == INT64_MAX)) {
        return a;
    }
    rnd = (enum AVRounding)(rnd & ~AV_ROUND_PASS_MINMAX);
    const __int128 b = (__int128)bq.num * cq.den;
    const __int128 c = (__int128)cq.num * bq.den;
    if (c == 0) return INT64_MIN;
    __int128 n = (__int128)a * b;
    __int128 d = c;
    if (d < 0) {
        n = -n;
        d = -d;
    }
    const int negative = n < 0;
    const __int128 magnitude = negative ? -n : n;
    __int128 q = magnitude / d;
    const __int128 r = magnitude % d;
    int up = 0;
    switch (rnd) {
        case AV_ROUND_ZERO:
            up = 0;
            break;
        case AV_ROUND_INF:
            up = r != 0;
            break;
        case AV_ROUND_DOWN:
            up = negative && r != 0;
            break;
        case AV_ROUND_UP:
            up = !negative && r != 0;
            break;
        default:  // AV_ROUND_NEAR_INF
            up = 2 * r >= d;
            break;
    }
    q += up;
    const __int128 result = negative ? -q : q;
    if (result > INT64_MAX || result < INT64_MIN) return INT64_MIN;
    return (int64_t)result;
}

int64_t av_rescale_q(int64_t a, AVRational bq, AVRational cq) {
    return av_rescale_q_rnd(a, bq, cq, AV_ROUND_NEAR_INF);
}

double av_display_rotation_get(const int32_t matrix[9]) {
    (void)matrix;
    return 0.0;
}

int av_parse_color(uint8_t* rgba_color, const char* color_string, int slen,
                   void* log_ctx) {
    (void)rgba_color;
    (void)color_string;
    (void)slen;
    (void)log_ctx;
    return AVERROR(ENOSYS);
}

enum AVPixelFormat av_get_pix_fmt(const char* name) {
    (void)name;
    return AV_PIX_FMT_NONE;
}

const char* av_get_pix_fmt_name(enum AVPixelFormat pix_fmt) {
    (void)pix_fmt;
    return NULL;
}

const AVPixFmtDescriptor* av_pix_fmt_desc_get(enum AVPixelFormat pix_fmt) {
    (void)pix_fmt;
    return NULL;
}

const char* av_color_primaries_name(enum AVColorPrimaries primaries) {
    (void)primaries;
    return NULL;
}

const char* av_color_range_name(enum AVColorRange range) {
    (void)range;
    return NULL;
}

const char* av_color_space_name(enum AVColorSpace space) {
    (void)space;
    return NULL;
}

const char* av_color_transfer_name(enum AVColorTransferCharacteristic trc) {
    (void)trc;
    return NULL;
}

void av_channel_layout_uninit(AVChannelLayout* channel_layout) {
    (void)channel_layout;
}

AVFrame* av_frame_alloc(void) { return NULL; }

void av_frame_free(AVFrame** frame) {
    if (frame != NULL) *frame = NULL;
}

void av_frame_unref(AVFrame* frame) { (void)frame; }

int av_frame_get_buffer(AVFrame* frame, int align) {
    (void)frame;
    (void)align;
    return AVERROR(ENOSYS);
}

int av_frame_copy(AVFrame* dst, const AVFrame* src) {
    (void)dst;
    (void)src;
    return AVERROR(ENOSYS);
}

int av_frame_copy_props(AVFrame* dst, const AVFrame* src) {
    (void)dst;
    (void)src;
    return AVERROR(ENOSYS);
}

struct AVSHA* av_sha_alloc(void) { return NULL; }

int av_sha_init(struct AVSHA* context, int bits) {
    (void)context;
    (void)bits;
    return AVERROR(ENOSYS);
}

void av_sha_update(struct AVSHA* ctx, const uint8_t* data, size_t len) {
    (void)ctx;
    (void)data;
    (void)len;
}

void av_sha_final(struct AVSHA* context, uint8_t* digest) {
    (void)context;
    (void)digest;
}

// libavcodec

AVPacket* av_packet_alloc(void) { return NULL; }

void av_packet_free(AVPacket** pkt) {
    if (pkt != NULL) *pkt = NULL;
}

void av_packet_unref(AVPacket* pkt) { (void)pkt; }

int av_new_packet(AVPacket* pkt, int size) {
    (void)pkt;
    (void)size;
    return AVERROR(ENOSYS);
}

#if LIBAVFORMAT_VERSION_MAJOR >= 62
// MotionMedia.cc and Ingest.cc read a display matrix this way from FFmpeg 8,
// and with av_stream_get_side_data before it.
const AVPacketSideData* av_packet_side_data_get(
    const AVPacketSideData* sd, int nb_sd, enum AVPacketSideDataType type) {
    (void)sd;
    (void)nb_sd;
    (void)type;
    return NULL;
}
#endif

const AVCodec* avcodec_find_decoder(enum AVCodecID id) {
    (void)id;
    return NULL;
}

const char* avcodec_get_name(enum AVCodecID id) {
    (void)id;
    return "unknown";
}

AVCodecContext* avcodec_alloc_context3(const AVCodec* codec) {
    (void)codec;
    return NULL;
}

void avcodec_free_context(AVCodecContext** avctx) {
    if (avctx != NULL) *avctx = NULL;
}

int avcodec_parameters_to_context(AVCodecContext* codec,
                                  const AVCodecParameters* par) {
    (void)codec;
    (void)par;
    return AVERROR(ENOSYS);
}

int avcodec_open2(AVCodecContext* avctx, const AVCodec* codec,
                  AVDictionary** options) {
    (void)avctx;
    (void)codec;
    (void)options;
    return AVERROR(ENOSYS);
}

int avcodec_send_packet(AVCodecContext* avctx, const AVPacket* avpkt) {
    (void)avctx;
    (void)avpkt;
    return AVERROR(ENOSYS);
}

int avcodec_receive_frame(AVCodecContext* avctx, AVFrame* frame) {
    (void)avctx;
    (void)frame;
    return AVERROR(ENOSYS);
}

void avcodec_flush_buffers(AVCodecContext* avctx) { (void)avctx; }

// libavformat

int avformat_open_input(AVFormatContext** ps, const char* url,
                        const AVInputFormat* fmt, AVDictionary** options) {
    (void)url;
    (void)fmt;
    (void)options;
    if (ps != NULL) *ps = NULL;
    return AVERROR(ENOSYS);
}

void avformat_close_input(AVFormatContext** s) {
    if (s != NULL) *s = NULL;
}

int avformat_find_stream_info(AVFormatContext* ic, AVDictionary** options) {
    (void)ic;
    (void)options;
    return AVERROR(ENOSYS);
}

int av_find_best_stream(AVFormatContext* ic, enum AVMediaType type,
                        int wanted_stream_nb, int related_stream,
                        const AVCodec** decoder_ret, int flags) {
    (void)ic;
    (void)type;
    (void)wanted_stream_nb;
    (void)related_stream;
    (void)flags;
    if (decoder_ret != NULL) *decoder_ret = NULL;
    return AVERROR_STREAM_NOT_FOUND;
}

int av_read_frame(AVFormatContext* s, AVPacket* pkt) {
    (void)s;
    (void)pkt;
    return AVERROR(ENOSYS);
}

int av_seek_frame(AVFormatContext* s, int stream_index, int64_t timestamp,
                  int flags) {
    (void)s;
    (void)stream_index;
    (void)timestamp;
    (void)flags;
    return AVERROR(ENOSYS);
}

#if LIBAVFORMAT_VERSION_MAJOR < 62
uint8_t* av_stream_get_side_data(const AVStream* stream,
                                 enum AVPacketSideDataType type, size_t* size) {
    (void)stream;
    (void)type;
    if (size != NULL) *size = 0;
    return NULL;
}
#endif

// libswresample

#if LIBSWRESAMPLE_VERSION_MAJOR >= 5
int swr_convert(struct SwrContext* s, uint8_t* const* out, int out_count,
                const uint8_t* const* in, int in_count) {
#else
int swr_convert(struct SwrContext* s, uint8_t** out, int out_count,
                const uint8_t** in, int in_count) {
#endif
    (void)s;
    (void)out;
    (void)out_count;
    (void)in;
    (void)in_count;
    return AVERROR(ENOSYS);
}

int swr_alloc_set_opts2(struct SwrContext** ps,
                        const AVChannelLayout* out_ch_layout,
                        enum AVSampleFormat out_sample_fmt, int out_sample_rate,
                        const AVChannelLayout* in_ch_layout,
                        enum AVSampleFormat in_sample_fmt, int in_sample_rate,
                        int log_offset, void* log_ctx) {
    (void)out_ch_layout;
    (void)out_sample_fmt;
    (void)out_sample_rate;
    (void)in_ch_layout;
    (void)in_sample_fmt;
    (void)in_sample_rate;
    (void)log_offset;
    (void)log_ctx;
    if (ps != NULL) *ps = NULL;
    return AVERROR(ENOSYS);
}

int swr_init(struct SwrContext* s) {
    (void)s;
    return AVERROR(ENOSYS);
}

void swr_free(struct SwrContext** s) {
    if (s != NULL) *s = NULL;
}

int64_t swr_get_delay(struct SwrContext* s, int64_t base) {
    (void)s;
    (void)base;
    return 0;
}

int swr_get_out_samples(struct SwrContext* s, int in_samples) {
    (void)s;
    (void)in_samples;
    return AVERROR(ENOSYS);
}

// libswscale

struct SwsContext* sws_getCachedContext(struct SwsContext* context, int srcW,
                                        int srcH, enum AVPixelFormat srcFormat,
                                        int dstW, int dstH,
                                        enum AVPixelFormat dstFormat, int flags,
                                        SwsFilter* srcFilter,
                                        SwsFilter* dstFilter,
                                        const double* param) {
    (void)context;
    (void)srcW;
    (void)srcH;
    (void)srcFormat;
    (void)dstW;
    (void)dstH;
    (void)dstFormat;
    (void)flags;
    (void)srcFilter;
    (void)dstFilter;
    (void)param;
    return NULL;
}

void sws_freeContext(struct SwsContext* swsContext) { (void)swsContext; }

const int* sws_getCoefficients(int colorspace) {
    (void)colorspace;
    static const int kNoCoefficients[4] = {0, 0, 0, 0};
    return kNoCoefficients;
}

int sws_setColorspaceDetails(struct SwsContext* c, const int inv_table[4],
                             int srcRange, const int table[4], int dstRange,
                             int brightness, int contrast, int saturation) {
    (void)c;
    (void)inv_table;
    (void)srcRange;
    (void)table;
    (void)dstRange;
    (void)brightness;
    (void)contrast;
    (void)saturation;
    return AVERROR(ENOSYS);
}

int sws_scale(struct SwsContext* c, const uint8_t* const srcSlice[],
              const int srcStride[], int srcSliceY, int srcSliceH,
              uint8_t* const dst[], const int dstStride[]) {
    (void)c;
    (void)srcSlice;
    (void)srcStride;
    (void)srcSliceY;
    (void)srcSliceH;
    (void)dst;
    (void)dstStride;
    return AVERROR(ENOSYS);
}
