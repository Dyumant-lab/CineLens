#include "ColorPipeline.h"

#include "FFmpeg.h"
#include "HdrConvert.h"

#include <algorithm>
#include <cstdio>
#include <thread>

namespace cl {

namespace {

// zscale accepts FFmpeg's numeric colour values, but only for the characteristics zimg
// implements; anything else falls back to Rec.709 (or BT.601 for SD).
int transferFor(int trc)
{
    switch (trc) {
    case 1: case 4: case 5: case 6: case 7: case 8: case 9: case 10:
    case 11: case 13: case 14: case 15: case 16: case 18:
        return trc;
    default:
        return 1;
    }
}

int primariesFor(int prim, int width, int height, bool picture)
{
    switch (prim) {
    case 1: case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 11: case 12: case 22:
        return prim;
    default:
        // Untagged pictures are sRGB (Rec.709 primaries) at any size; only SD video is SMPTE-C.
        return (picture || looksHd(width, height)) ? 1 : 6;
    }
}

int matrixFor(int spc, int width, int height, bool rgb)
{
    if (rgb)
        return 0;
    switch (spc) {
    case 1: case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 12: case 13: case 14:
        return spc;
    default:
        return looksHd(width, height) ? 1 : 6;
    }
}

const char* chromaFor(int loc)
{
    switch (loc) {
    case AVCHROMA_LOC_CENTER: return "center";
    case AVCHROMA_LOC_TOPLEFT: return "topleft";
    case AVCHROMA_LOC_TOP: return "top";
    case AVCHROMA_LOC_BOTTOMLEFT: return "bottomleft";
    case AVCHROMA_LOC_BOTTOM: return "bottom";
    default: return "left"; // MPEG-2/H.264/HEVC default
    }
}

bool isRgb(int format)
{
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(format));
    return d && (d->flags & AV_PIX_FMT_FLAG_RGB);
}

bool hasAlpha(int format)
{
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(format));
    return d && ((d->flags & AV_PIX_FMT_FLAG_ALPHA) || format == AV_PIX_FMT_PAL8); // a palette can hold transparent entries
}

bool is420(const std::string& pixFmt)
{
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(av_get_pix_fmt(pixFmt.c_str()));
    return d && d->log2_chroma_h > 0;
}

} // namespace

std::string sourceToWorkingFilter(const AVFrame* src, int outW, int outH, bool keepAlpha, bool picture)
{
    const bool rgb = isRgb(src->format);
    const bool fullRange = rgb || src->color_range == AVCOL_RANGE_JPEG
                           || src->format == AV_PIX_FMT_YUVJ420P || src->format == AV_PIX_FMT_YUVJ422P
                           || src->format == AV_PIX_FMT_YUVJ444P;
    const bool alpha = keepAlpha && hasAlpha(src->format);
    // A palette picture (pal8) may have transparent palette entries. zscale cannot read a palette, and the automatic
    // conversion in front of it drops the alpha, so expand the palette to planar RGBA here.
    const char* expand = src->format == AV_PIX_FMT_PAL8 ? (alpha ? "format=gbrap," : "format=gbrp,") : "";
    char buf[512];
    if (isHdrTransfer(src->color_trc)) {
        // HDR: YUV -> RGB and scaling only. The colour itself is converted afterwards by HdrToSdr (exact EOTF,
        // reference white, primaries, highlight roll-off), which needs the values still in the source transfer.
        const int prim = (src->color_primaries == 1 || src->color_primaries == 12) ? int(src->color_primaries) : 9;
        const int spc = (src->colorspace == AVCOL_SPC_UNSPECIFIED || src->colorspace == AVCOL_SPC_RESERVED) ? 9 : int(src->colorspace);
        std::snprintf(buf, sizeof buf,
                      "zscale=w=%d:h=%d:f=spline36:agamma=0"
                      ":tin=%d:pin=%d:min=%d:rin=%s:cin=%s"
                      ":t=%d:p=%d:r=full,format=%s",
                      outW, outH, int(src->color_trc), prim, matrixFor(spc, src->width, src->height, rgb), fullRange ? "full" : "limited",
                      chromaFor(src->chroma_location), int(src->color_trc), prim, alpha ? "gbrapf32le" : "gbrpf32le");
        return buf;
    }
    std::snprintf(buf, sizeof buf,
                  "%szscale=w=%d:h=%d:f=spline36:agamma=0"
                  ":tin=%d:pin=%d:min=%d:rin=%s:cin=%s"
                  ":t=1:p=1:r=full,format=%s",
                  expand, outW, outH, transferFor(src->color_trc), primariesFor(src->color_primaries, src->width, src->height, picture),
                  matrixFor(src->colorspace, src->width, src->height, rgb), fullRange ? "full" : "limited",
                  chromaFor(src->chroma_location), alpha ? "gbrapf32le" : "gbrpf32le");
    return buf;
}

std::string workingToOutputFilter(const std::string& pixFmt)
{
    // Point decimation is exact for co-sited (left) 4:2:2 chroma; 4:2:0 needs a real filter.
    const char* chromaFilter = is420(pixFmt) ? "spline36" : "point";
    char buf[512];
    std::snprintf(buf, sizeof buf,
                  "zscale=f=%s:agamma=0:tin=1:pin=1:min=0:rin=full"
                  ":t=1:p=1:m=1:r=limited:c=left:d=error_diffusion,format=%s",
                  chromaFilter, pixFmt.c_str());
    return buf;
}

std::string hdrToOutputFilter(const std::string& pixFmt, int trc)
{
    // Same transfer and primaries in and out (SdrToHdr did that part), so zimg only does RGB -> BT.2020 YCbCr.
    char buf[512];
    std::snprintf(buf, sizeof buf,
                  "zscale=f=%s:agamma=0:tin=%d:pin=9:min=0:rin=full:t=%d:p=9:m=9:r=limited:c=left:d=error_diffusion,format=%s",
                  is420(pixFmt) ? "spline36" : "point", trc, trc, pixFmt.c_str());
    return buf;
}

std::string passthroughToOutputFilter(const AVFrame* src, const std::string& pixFmt)
{
    // Same matrix in and out, so zimg only changes depth (with dithering when reducing it)
    // and resamples chroma if the subsampling differs.
    char buf[512];
    std::snprintf(buf, sizeof buf,
                  "zscale=f=spline36:agamma=0:tin=1:pin=1:min=1:rin=limited:cin=%s"
                  ":t=1:p=1:m=1:r=limited:c=left:d=error_diffusion,format=%s",
                  chromaFor(src->chroma_location), pixFmt.c_str());
    return buf;
}

// ---------------------------------------------------------------- FilterGraph

FilterGraph::~FilterGraph()
{
    reset();
    av_frame_free(&out_);
}

void FilterGraph::reset()
{
    avfilter_graph_free(&graph_);
    src_ = sink_ = nullptr;
    key_.clear();
}

bool FilterGraph::configure(const AVFrame* in, const std::string& filters, std::string& error)
{
    reset();
    graph_ = avfilter_graph_alloc();
    graph_->nb_threads = int(std::max(1u, std::thread::hardware_concurrency()));

    char args[256];
    std::snprintf(args, sizeof args,
                  "video_size=%dx%d:pix_fmt=%d:time_base=1/1:pixel_aspect=1/1:colorspace=%d:range=%d",
                  in->width, in->height, in->format, int(in->colorspace), int(in->color_range));
    int r = avfilter_graph_create_filter(&src_, avfilter_get_by_name("buffer"), "in", args, nullptr, graph_);
    if (r >= 0)
        r = avfilter_graph_create_filter(&sink_, avfilter_get_by_name("buffersink"), "out", nullptr, nullptr, graph_);
    if (r < 0) {
        error = "filter setup failed: " + avError(r);
        reset();
        return false;
    }

    AVFilterInOut* outputs = avfilter_inout_alloc();
    AVFilterInOut* inputs = avfilter_inout_alloc();
    outputs->name = av_strdup("in");
    outputs->filter_ctx = src_;
    inputs->name = av_strdup("out");
    inputs->filter_ctx = sink_;
    r = avfilter_graph_parse_ptr(graph_, filters.c_str(), &inputs, &outputs, nullptr);
    avfilter_inout_free(&inputs);
    avfilter_inout_free(&outputs);
    if (r >= 0)
        r = avfilter_graph_config(graph_, nullptr);
    if (r < 0) {
        error = "filter chain '" + filters + "' failed: " + avError(r);
        reset();
        return false;
    }
    return true;
}

AVFrame* FilterGraph::run(const AVFrame* in, const std::string& filters, std::string& error)
{
    char keyBuf[96];
    std::snprintf(keyBuf, sizeof keyBuf, "%dx%d/%d/%d/%d|", in->width, in->height, in->format,
                  int(in->colorspace), int(in->color_range));
    const std::string key = keyBuf + filters;
    if (key != key_) {
        if (!configure(in, filters, error))
            return nullptr;
        key_ = key;
    }
    if (!out_)
        out_ = av_frame_alloc();
    av_frame_unref(out_);

    int r = av_buffersrc_add_frame_flags(src_, const_cast<AVFrame*>(in), AV_BUFFERSRC_FLAG_KEEP_REF);
    if (r >= 0)
        r = av_buffersink_get_frame(sink_, out_);
    if (r < 0) {
        error = "filtering failed: " + avError(r);
        reset();
        return nullptr;
    }
    return out_;
}

} // namespace cl
