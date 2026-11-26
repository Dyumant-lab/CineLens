#include "GpuPreview.h"

#include "engine/ColorPipeline.h"
#include "engine/FFmpeg.h"

#include <QDebug>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

namespace {

const char* kVertexShader = R"GLSL(
#version 330 core
void main()
{
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

// One layer drawn over the canvas so far. Every pixel of the canvas runs it; pixels outside the layer pass the backdrop on.
// The maths mirrors the CPU preview (engine/Renderer.cpp): the same blend formulas, key, grade and LUT order.
const char* kLayerShader = R"GLSL(
#version 330 core
out vec4 outColor;

uniform sampler2D uBack;
uniform int uMode;            // 0 video, 1 image, 2 dip
uniform bool uLinear;         // blend in linear light
uniform int uBlend;
uniform float uOpacity;
uniform vec2 uReveal;         // visible canvas columns [x0, x1)

uniform vec2 uLayerPos;       // top-left of the layer on the canvas
uniform vec2 uLayerSize;
uniform vec2 uSinCos;         // clip rotation (radians): sin, cos

// video
uniform sampler2D uYA;
uniform sampler2D uUA;
uniform sampler2D uVA;
uniform sampler2D uYB;
uniform sampler2D uUB;
uniform sampler2D uVB;
uniform bool uHasB;
uniform float uWeight;
uniform int uSrcRot;
uniform vec4 uYuvK;           // Cr->R, Cb->G, Cr->G, Cb->B
uniform vec4 uYuvRange;       // code scale, luma offset, luma range, chroma range  (codes, 8 or 10 bit)
uniform float uChromaOff;     // 128 << (bits - 8)

uniform bool uStab;
uniform vec4 uStabM;          // a b c d
uniform vec2 uStabT;

uniform bool uKeyOn;
uniform vec4 uKey;            // cb0 cr0 similarity smoothness
uniform float uKeySpill;
uniform int uKeyDom;

uniform int uLutA;            // 0 none, 1 1D, 3 3D (before the grade)
uniform int uLutB;            // after the grade
uniform sampler3D uLut3A;
uniform sampler3D uLut3B;
uniform sampler2D uLut1A;
uniform sampler2D uLut1B;
uniform vec4 uLutDomA;        // xyz = domain min, w = size
uniform vec3 uLutScaleA;      // 1 / (max - min)
uniform vec4 uLutDomB;
uniform vec3 uLutScaleB;
uniform float uLutMix;

uniform bool uGrade;
uniform vec3 uGain;
uniform float uContrast;
uniform float uSaturation;

uniform bool uCurves;
uniform sampler2D uCurve;

// image
uniform sampler2D uImg;

// dip
uniform float uLevel;
uniform float uAmount;

const float kBreak = 4.5 * 0.018053968510807;
const float kA = 1.09929682680944;
const float kB = 0.09929682680944;

float toLin1(float v)
{
    v = max(v, 0.0);
    return v < kBreak ? v / 4.5 : pow((v + kB) / kA, 1.0 / 0.45);
}
float toGam1(float l)
{
    l = max(l, 0.0);
    return l < 0.018053968510807 ? 4.5 * l : kA * pow(l, 0.45) - kB;
}
vec3 toLin(vec3 v) { return vec3(toLin1(v.r), toLin1(v.g), toLin1(v.b)); }
vec3 toGam(vec3 v) { return vec3(toGam1(v.r), toGam1(v.g), toGam1(v.b)); }

float blendCh(float b, float s)
{
    switch (uBlend) {
    case 1: return b * s;
    case 2: return b + s - b * s;
    case 3: return b <= 0.5 ? 2.0 * b * s : 1.0 - 2.0 * (1.0 - b) * (1.0 - s);
    case 4: {
        if (s <= 0.5)
            return b - (1.0 - 2.0 * s) * b * (1.0 - b);
        float d = b <= 0.25 ? ((16.0 * b - 12.0) * b + 4.0) * b : sqrt(max(b, 0.0));
        return b + (2.0 * s - 1.0) * (d - b);
    }
    case 5: return b + s;
    case 6: return min(b, s);
    case 7: return max(b, s);
    case 8: return abs(b - s);
    default: return s;
    }
}

vec3 yuvToRgb(sampler2D ty, sampler2D tu, sampler2D tv, vec2 uv)
{
    float y = texture(ty, uv).r * uYuvRange.x;
    float cb = texture(tu, uv).r * uYuvRange.x;
    float cr = texture(tv, uv).r * uYuvRange.x;
    y = (y - uYuvRange.y) / uYuvRange.z;
    cb = (cb - uChromaOff) / uYuvRange.w;
    cr = (cr - uChromaOff) / uYuvRange.w;
    return vec3(y + uYuvK.x * cr, y - uYuvK.y * cb - uYuvK.z * cr, y + uYuvK.w * cb);
}

float keyPixel(inout vec3 c)
{
    float y = dot(c, vec3(0.2126, 0.7152, 0.0722));
    float cb = (c.b - y) / 1.8556 - uKey.x;
    float cr = (c.r - y) / 1.5748 - uKey.y;
    float d = sqrt(cb * cb + cr * cr);
    float a = clamp((d - uKey.z) / uKey.w, 0.0, 1.0);
    a = a * a * (3.0 - 2.0 * a);
    if (uKeySpill > 0.0 && a > 0.0) {
        float dom = c[uKeyDom];
        float o1 = c[(uKeyDom + 1) % 3];
        float o2 = c[(uKeyDom + 2) % 3];
        c[uKeyDom] = dom - uKeySpill * max(0.0, dom - max(o1, o2));
    }
    return a;
}

vec3 lut3(sampler3D t, vec4 dom, vec3 scale, vec3 c)
{
    vec3 q = clamp((c - dom.xyz) * scale, 0.0, 1.0);
    return texture(t, (q * (dom.w - 1.0) + 0.5) / dom.w).rgb;
}
vec3 lut1(sampler2D t, vec4 dom, vec3 scale, vec3 c)
{
    vec3 q = (clamp((c - dom.xyz) * scale, 0.0, 1.0) * (dom.w - 1.0) + 0.5) / dom.w;
    return vec3(texture(t, vec2(q.r, 0.5)).r, texture(t, vec2(q.g, 0.5)).g, texture(t, vec2(q.b, 0.5)).b);
}

void main()
{
    vec2 frag = gl_FragCoord.xy; // x + 0.5, y + 0.5 of the canvas pixel; row 0 is the top of the picture
    vec4 back = texelFetch(uBack, ivec2(frag), 0);

    if (uMode == 2) { // dip to black / white
        vec3 b = back.rgb;
        vec3 r;
        if (uLinear) {
            vec3 bl = toLin(b);
            r = toGam(bl + (vec3(uLevel) - bl) * uAmount);
        } else {
            r = b + (vec3(uLevel) - b) * uAmount;
        }
        outColor = vec4(r, 1.0);
        return;
    }

    // where this canvas pixel falls in the layer (turned about the layer's centre)
    vec2 centre = uLayerPos + 0.5 * uLayerSize;
    vec2 d = frag - centre;
    vec2 pr = vec2(uSinCos.y * d.x + uSinCos.x * d.y, -uSinCos.x * d.x + uSinCos.y * d.y);
    float cover = clamp(min(0.5 * uLayerSize.x - abs(pr.x), 0.5 * uLayerSize.y - abs(pr.y)) + 0.5, 0.0, 1.0);
    float column = floor(frag.x);
    if (column < uReveal.x || column >= uReveal.y)
        cover = 0.0;
    vec2 lp = pr + 0.5 * uLayerSize; // layer pixel position (continuous, pixel centres at +0.5)

    vec3 s;
    float alpha = 1.0;
    if (uMode == 1) {
        vec4 px = texelFetch(uImg, clamp(ivec2(floor(lp)), ivec2(0), ivec2(uLayerSize) - 1), 0);
        s = px.rgb;
        alpha = px.a;
    } else {
        vec2 p = lp;
        if (uStab) {
            vec2 o = p - 0.5 * uLayerSize - uStabT;
            p = clamp(vec2(uStabM.x * o.x + uStabM.y * o.y, uStabM.z * o.x + uStabM.w * o.y) + 0.5 * uLayerSize,
                      vec2(0.5), uLayerSize - 0.5);
        }
        vec2 u = p / uLayerSize;
        if (uSrcRot == 90) u = vec2(u.y, 1.0 - u.x);
        else if (uSrcRot == 270) u = vec2(1.0 - u.y, u.x);
        else if (uSrcRot == 180) u = vec2(1.0) - u;

        s = clamp(yuvToRgb(uYA, uUA, uVA, u), 0.0, 1.0);
        if (uHasB) {
            vec3 s2 = clamp(yuvToRgb(uYB, uUB, uVB, u), 0.0, 1.0);
            if (uLinear)
                s = toGam(toLin(s) * (1.0 - uWeight) + toLin(s2) * uWeight);
            else
                s = s + (s2 - s) * uWeight;
        }
        if (uKeyOn)
            alpha = keyPixel(s);
        if (uLutA == 3) s = mix(s, lut3(uLut3A, uLutDomA, uLutScaleA, s), uLutMix);
        else if (uLutA == 1) s = mix(s, lut1(uLut1A, uLutDomA, uLutScaleA, s), uLutMix);
        if (uGrade) {
            s = (s * uGain - 0.5) * uContrast + 0.5;
            float y = dot(s, vec3(0.2126, 0.7152, 0.0722));
            s = max(vec3(0.0), vec3(y) + (s - vec3(y)) * uSaturation);
        }
        if (uLutB == 3) s = mix(s, lut3(uLut3B, uLutDomB, uLutScaleB, s), uLutMix);
        else if (uLutB == 1) s = mix(s, lut1(uLut1B, uLutDomB, uLutScaleB, s), uLutMix);
        if (uCurves) {
            vec3 q = (clamp(s, 0.0, 1.0) * 255.0 + 0.5) / 256.0;
            s = vec3(texture(uCurve, vec2(q.r, 0.5)).r, texture(uCurve, vec2(q.g, 0.5)).g, texture(uCurve, vec2(q.b, 0.5)).b);
        }
        s = clamp(s, 0.0, 1.0);
    }

    float a = alpha * uOpacity * cover;
    if (a <= 0.0) {
        outColor = back;
        return;
    }
    vec3 b = back.rgb;
    vec3 r;
    if (uLinear) {
        vec3 bl = toLin(b), sl = toLin(s);
        vec3 m = vec3(blendCh(bl.r, sl.r), blendCh(bl.g, sl.g), blendCh(bl.b, sl.b));
        r = toGam(bl + (m - bl) * a);
    } else {
        vec3 m = vec3(blendCh(b.r, s.r), blendCh(b.g, s.g), blendCh(b.b, s.b));
        r = b + (m - b) * a;
    }
    outColor = vec4(r, 1.0);
}
)GLSL";

const char* kCopyShader = R"GLSL(
#version 330 core
out vec4 outColor;
uniform sampler2D uSrc;
void main()
{
    outColor = vec4(clamp(texelFetch(uSrc, ivec2(gl_FragCoord.xy), 0).rgb, 0.0, 1.0), 1.0);
}
)GLSL";

// Texture units, one per sampler (two sampler types must never share a unit).
enum Unit { kBack = 0, kYA, kUA, kVA, kYB, kUB, kVB, kImg, kLut3A, kLut3B, kLut1A, kLut1B, kCurve, kScratch, kUnitCount }; // kScratch: uploads bind here so they never disturb the units above

} // namespace

struct GpuPreview::Impl {
    QOffscreenSurface* surface = nullptr;
    QOpenGLContext* context = nullptr;
    QOpenGLFunctions_3_3_Core* gl = nullptr;
    bool failed = false;
    QString error;
    QString adapter;

    GLuint layerProgram = 0, copyProgram = 0, vao = 0;
    GLuint canvasTex[2] = {0, 0}, canvasFbo[2] = {0, 0};
    GLuint finalTex = 0, finalFbo = 0;
    int canvasW = 0, canvasH = 0;

    struct Plane {
        GLuint tex = 0;
        int w = 0, h = 0, bytes = 0;
    };
    Plane planes[6];
    struct ImageTex {
        GLuint tex = 0;
        int w = 0, h = 0;
        uint64_t version = 0;
    };
    ImageTex scratchImage;
    std::map<int, ImageTex> cachedImages;
    GLuint curveTex = 0;
    struct LutTex {
        std::shared_ptr<const cl::Lut> lut; // keeps the table alive so its address stays unique
        GLuint tex = 0;
        uint64_t used = 0;
    };
    std::map<const cl::Lut*, LutTex> luts;
    uint64_t frameCounter = 0;
    GLuint dummy3D = 0, dummy2D = 0;

    // ---- setup
    bool ensureContext();
    bool buildPrograms();
    bool buildCanvas(int w, int h);
    GLuint compile(GLenum type, const char* src);
    GLuint link(const char* vs, const char* fs);

    // ---- drawing
    bool drawLayer(const cl::PlanLayer& L, bool linear, int source, int target);
    bool uploadVideo(const cl::PlanLayer& L, bool mip);
    void uploadPlane(Plane& p, const AVFrame* f, int index, bool mip);
    GLuint lutTexture(const std::shared_ptr<const cl::Lut>& lut);
    void setInt(const char* name, int v) { gl->glUniform1i(gl->glGetUniformLocation(layerProgram, name), v); }
    void setFloat(const char* name, float v) { gl->glUniform1f(gl->glGetUniformLocation(layerProgram, name), v); }
    void set2(const char* name, float a, float b) { gl->glUniform2f(gl->glGetUniformLocation(layerProgram, name), a, b); }
    void set3(const char* name, float a, float b, float c) { gl->glUniform3f(gl->glGetUniformLocation(layerProgram, name), a, b, c); }
    void set4(const char* name, float a, float b, float c, float d) { gl->glUniform4f(gl->glGetUniformLocation(layerProgram, name), a, b, c, d); }
    void bindTex(int unit, GLenum target, GLuint tex)
    {
        gl->glActiveTexture(GL_TEXTURE0 + unit);
        gl->glBindTexture(target, tex);
    }
    void freeAll();
};

GpuPreview::GpuPreview() : d(std::make_unique<Impl>())
{
    d->surface = new QOffscreenSurface();
    QSurfaceFormat fmt;
    fmt.setVersion(3, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    d->surface->setFormat(fmt);
    d->surface->create();
}

GpuPreview::~GpuPreview()
{
    release();
    delete d->surface;
}

bool GpuPreview::failed() const
{
    return d->failed;
}

QString GpuPreview::adapter() const
{
    return d->adapter;
}

QString GpuPreview::lastError() const
{
    return d->error;
}

GLuint GpuPreview::Impl::compile(GLenum type, const char* src)
{
    const GLuint s = gl->glCreateShader(type);
    gl->glShaderSource(s, 1, &src, nullptr);
    gl->glCompileShader(s);
    GLint ok = 0;
    gl->glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048] = {};
        gl->glGetShaderInfoLog(s, sizeof(log) - 1, nullptr, log);
        error = QString("shader: ") + log;
        gl->glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint GpuPreview::Impl::link(const char* vs, const char* fs)
{
    const GLuint v = compile(GL_VERTEX_SHADER, vs);
    const GLuint f = v ? compile(GL_FRAGMENT_SHADER, fs) : 0;
    if (!v || !f) {
        if (v)
            gl->glDeleteShader(v);
        return 0;
    }
    const GLuint p = gl->glCreateProgram();
    gl->glAttachShader(p, v);
    gl->glAttachShader(p, f);
    gl->glLinkProgram(p);
    gl->glDeleteShader(v);
    gl->glDeleteShader(f);
    GLint ok = 0;
    gl->glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048] = {};
        gl->glGetProgramInfoLog(p, sizeof(log) - 1, nullptr, log);
        error = QString("link: ") + log;
        gl->glDeleteProgram(p);
        return 0;
    }
    return p;
}

bool GpuPreview::Impl::ensureContext()
{
    if (context)
        return true;
    if (!surface || !surface->isValid()) {
        error = "no off-screen surface";
        return false;
    }
    context = new QOpenGLContext();
    QSurfaceFormat fmt;
    fmt.setVersion(3, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    context->setFormat(fmt);
    if (!context->create() || !context->makeCurrent(surface)) {
        error = "cannot create an OpenGL 3.3 context";
        delete context;
        context = nullptr;
        return false;
    }
    gl = QOpenGLVersionFunctionsFactory::get<QOpenGLFunctions_3_3_Core>(context);
    if (!gl) {
        error = "OpenGL 3.3 functions are not available";
        return false;
    }
    adapter = QString::fromLatin1(reinterpret_cast<const char*>(gl->glGetString(GL_RENDERER)));
    GLint units = 0;
    gl->glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &units);
    if (units < kUnitCount) {
        error = "too few texture units";
        return false;
    }
    if (!buildPrograms())
        return false;
    gl->glGenVertexArrays(1, &vao);
    // 1x1 stand-ins so every sampler always has a texture of the right type bound
    const float zero[4] = {0, 0, 0, 0};
    gl->glGenTextures(1, &dummy2D);
    gl->glBindTexture(GL_TEXTURE_2D, dummy2D);
    gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, zero);
    gl->glGenTextures(1, &dummy3D);
    gl->glBindTexture(GL_TEXTURE_3D, dummy3D);
    gl->glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA32F, 1, 1, 1, 0, GL_RGBA, GL_FLOAT, zero);
    return true;
}

bool GpuPreview::Impl::buildPrograms()
{
    layerProgram = link(kVertexShader, kLayerShader);
    if (!layerProgram)
        return false;
    copyProgram = link(kVertexShader, kCopyShader);
    return copyProgram != 0;
}

bool GpuPreview::Impl::buildCanvas(int w, int h)
{
    if (w == canvasW && h == canvasH && canvasTex[0])
        return true;
    for (int i = 0; i < 2; ++i) {
        if (canvasFbo[i])
            gl->glDeleteFramebuffers(1, &canvasFbo[i]);
        if (canvasTex[i])
            gl->glDeleteTextures(1, &canvasTex[i]);
    }
    if (finalFbo)
        gl->glDeleteFramebuffers(1, &finalFbo);
    if (finalTex)
        gl->glDeleteTextures(1, &finalTex);
    auto makeTarget = [&](GLuint& tex, GLuint& fbo, GLint internal, GLenum format, GLenum type) {
        gl->glGenTextures(1, &tex);
        gl->glBindTexture(GL_TEXTURE_2D, tex);
        gl->glTexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, format, type, nullptr);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl->glGenFramebuffers(1, &fbo);
        gl->glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        return gl->glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    };
    bool ok = true;
    for (int i = 0; i < 2; ++i)
        ok = makeTarget(canvasTex[i], canvasFbo[i], GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT) && ok;
    ok = makeTarget(finalTex, finalFbo, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE) && ok;
    canvasW = w;
    canvasH = h;
    if (!ok)
        error = "framebuffer is not complete";
    return ok;
}

void GpuPreview::Impl::uploadPlane(Plane& p, const AVFrame* f, int index, bool mip)
{
    const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(AVPixelFormat(f->format));
    const int bytes = desc->comp[0].depth > 8 ? 2 : 1;
    const int w = index == 0 ? f->width : AV_CEIL_RSHIFT(f->width, desc->log2_chroma_w);
    const int h = index == 0 ? f->height : AV_CEIL_RSHIFT(f->height, desc->log2_chroma_h);
    gl->glActiveTexture(GL_TEXTURE0 + kScratch);
    if (!p.tex)
        gl->glGenTextures(1, &p.tex);
    gl->glBindTexture(GL_TEXTURE_2D, p.tex);
    gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, f->linesize[index] / bytes);
    const GLenum type = bytes == 1 ? GL_UNSIGNED_BYTE : GL_UNSIGNED_SHORT;
    if (p.w != w || p.h != h || p.bytes != bytes) {
        gl->glTexImage2D(GL_TEXTURE_2D, 0, bytes == 1 ? GL_R8 : GL_R16, w, h, 0, GL_RED, type, f->data[index]);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        p.w = w;
        p.h = h;
        p.bytes = bytes;
    } else {
        gl->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RED, type, f->data[index]);
    }
    gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mip ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    if (mip)
        gl->glGenerateMipmap(GL_TEXTURE_2D);
}

GLuint GpuPreview::Impl::lutTexture(const std::shared_ptr<const cl::Lut>& lut)
{
    auto it = luts.find(lut.get());
    if (it == luts.end()) {
        if (luts.size() >= 8) { // forget the least recently used table
            auto old = luts.begin();
            for (auto j = luts.begin(); j != luts.end(); ++j)
                if (j->second.used < old->second.used)
                    old = j;
            gl->glDeleteTextures(1, &old->second.tex);
            luts.erase(old);
        }
        gl->glActiveTexture(GL_TEXTURE0 + kScratch);
        LutTex t;
        t.lut = lut;
        gl->glGenTextures(1, &t.tex);
        gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        if (lut->dims == 3) {
            gl->glBindTexture(GL_TEXTURE_3D, t.tex);
            gl->glTexImage3D(GL_TEXTURE_3D, 0, GL_RGB32F, lut->size, lut->size, lut->size, 0, GL_RGB, GL_FLOAT, lut->data.data());
            gl->glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            gl->glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            gl->glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        } else {
            gl->glBindTexture(GL_TEXTURE_2D, t.tex);
            gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB32F, lut->size, 1, 0, GL_RGB, GL_FLOAT, lut->data.data());
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        it = luts.emplace(lut.get(), std::move(t)).first;
    }
    it->second.used = ++frameCounter;
    return it->second.tex;
}

bool GpuPreview::Impl::drawLayer(const cl::PlanLayer& L, bool linear, int source, int target)
{
    using Kind = cl::PlanLayer::Kind;
    gl->glBindFramebuffer(GL_FRAMEBUFFER, canvasFbo[target]);
    gl->glViewport(0, 0, canvasW, canvasH);
    gl->glUseProgram(layerProgram);
    bindTex(kBack, GL_TEXTURE_2D, canvasTex[source]);
    setInt("uBack", kBack);
    setInt("uLinear", linear ? 1 : 0);
    setInt("uBlend", int(L.blend));
    setFloat("uOpacity", L.opacity);
    setInt("uMode", L.kind == Kind::Video ? 0 : (L.kind == Kind::Image ? 1 : 2));

    // every sampler gets a texture of its own type, real or stand-in
    bindTex(kImg, GL_TEXTURE_2D, dummy2D);
    for (int u : {kYA, kUA, kVA, kYB, kUB, kVB, kLut1A, kLut1B, kCurve})
        bindTex(u, GL_TEXTURE_2D, dummy2D);
    bindTex(kLut3A, GL_TEXTURE_3D, dummy3D);
    bindTex(kLut3B, GL_TEXTURE_3D, dummy3D);
    setInt("uYA", kYA); setInt("uUA", kUA); setInt("uVA", kVA);
    setInt("uYB", kYB); setInt("uUB", kUB); setInt("uVB", kVB);
    setInt("uImg", kImg);
    setInt("uLut3A", kLut3A); setInt("uLut3B", kLut3B); setInt("uLut1A", kLut1A); setInt("uLut1B", kLut1B);
    setInt("uCurve", kCurve);

    if (L.kind == Kind::Dip) {
        setFloat("uLevel", L.level);
        setFloat("uAmount", L.amount);
        gl->glDrawArrays(GL_TRIANGLES, 0, 3);
        return true;
    }

    const double radians = L.turn * 3.14159265358979323846 / 180.0;
    set2("uLayerPos", float(L.x), float(L.y));
    set2("uLayerSize", float(L.w), float(L.h));
    set2("uSinCos", float(std::sin(radians)), float(std::cos(radians)));
    set2("uReveal", float(L.rx0), float(L.rx1));

    if (L.kind == Kind::Image) {
        const uint32_t* px = L.cached ? L.cached : L.pixels.data();
        if (!px || L.w <= 0 || L.h <= 0)
            return true;
        ImageTex* t = &scratchImage;
        bool fresh = false;
        if (L.cached) {
            t = &cachedImages[L.cacheId];
            fresh = t->version != L.cacheVersion;
        } else {
            fresh = true;
        }
        gl->glActiveTexture(GL_TEXTURE0 + kImg);
        if (!t->tex)
            gl->glGenTextures(1, &t->tex);
        gl->glBindTexture(GL_TEXTURE_2D, t->tex);
        if (fresh) {
            gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            if (t->w != L.w || t->h != L.h) {
                gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, L.w, L.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
                gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                t->w = L.w;
                t->h = L.h;
            } else {
                gl->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, L.w, L.h, GL_RGBA, GL_UNSIGNED_BYTE, px);
            }
            t->version = L.cacheVersion;
        }
        gl->glDrawArrays(GL_TRIANGLES, 0, 3);
        return true;
    }

    // ---- video
    const AVFrame* A = L.a.get();
    if (!A)
        return true;
    const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(AVPixelFormat(A->format));
    const int bits = desc->comp[0].depth;
    const bool quarter = L.rotation == 90 || L.rotation == 270;
    const double srcW = quarter ? A->height : A->width;
    const double ratio = srcW / std::max(1, quarter ? L.h : L.w);
    const bool mip = ratio > 1.3;
    for (int i = 0; i < 3; ++i) {
        uploadPlane(planes[i], A, i, mip);
        bindTex(kYA + i, GL_TEXTURE_2D, planes[i].tex);
    }
    setInt("uHasB", L.b ? 1 : 0);
    if (L.b) {
        for (int i = 0; i < 3; ++i) {
            uploadPlane(planes[3 + i], L.b.get(), i, mip);
            bindTex(kYB + i, GL_TEXTURE_2D, planes[3 + i].tex);
        }
        setFloat("uWeight", L.weight);
    }
    setInt("uSrcRot", L.rotation);

    // colour matrix and range, as swscale would pick them
    int spc = A->colorspace;
    if (spc == AVCOL_SPC_UNSPECIFIED || spc == AVCOL_SPC_RESERVED)
        spc = cl::looksHd(A->width, A->height) ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
    float kr, kb;
    if (spc == AVCOL_SPC_BT2020_NCL) { kr = 0.2627f; kb = 0.0593f; }
    else if (spc == AVCOL_SPC_BT709) { kr = 0.2126f; kb = 0.0722f; }
    else { kr = 0.299f; kb = 0.114f; }
    const float kg = 1.0f - kr - kb;
    set4("uYuvK", 2.0f * (1.0f - kr), 2.0f * kb * (1.0f - kb) / kg, 2.0f * kr * (1.0f - kr) / kg, 2.0f * (1.0f - kb));
    const bool full = A->color_range == AVCOL_RANGE_JPEG || A->format == AV_PIX_FMT_YUVJ420P || A->format == AV_PIX_FMT_YUVJ422P
                      || A->format == AV_PIX_FMT_YUVJ444P;
    const float shift = float(1 << (bits - 8));
    const float maxCode = float((1 << bits) - 1);
    const float codeScale = bits > 8 ? 65535.0f : 255.0f; // a normalised sample times this is the code value
    if (full)
        set4("uYuvRange", codeScale, 0.0f, maxCode, maxCode);
    else
        set4("uYuvRange", codeScale, 16.0f * shift, 219.0f * shift, 224.0f * shift);
    setFloat("uChromaOff", 128.0f * shift);

    setInt("uStab", L.hasStab ? 1 : 0);
    if (L.hasStab) {
        const double s = L.stab.scale * L.stabZoom, cs = std::cos(-L.stab.rot) / s, sn = std::sin(-L.stab.rot) / s;
        set4("uStabM", float(cs), float(-sn), float(sn), float(cs));
        set2("uStabT", float(L.stab.tx * L.w), float(L.stab.ty * L.w));
    }
    setInt("uKeyOn", L.keyOn ? 1 : 0);
    if (L.keyOn) {
        set4("uKey", L.keyCb0, L.keyCr0, L.keySimilarity, L.keySmoothness);
        setFloat("uKeySpill", L.keySpill);
        setInt("uKeyDom", L.keyDominant);
    }
    auto setLut = [&](const std::shared_ptr<const cl::Lut>& lut, const char* mode, const char* dom, const char* scale, int unit3, int unit1) {
        if (!lut || lut->data.empty() || (lut->dims != 1 && lut->dims != 3)) {
            setInt(mode, 0);
            return;
        }
        const GLuint tex = lutTexture(lut);
        if (lut->dims == 3)
            bindTex(unit3, GL_TEXTURE_3D, tex);
        else
            bindTex(unit1, GL_TEXTURE_2D, tex);
        setInt(mode, lut->dims);
        set4(dom, lut->domainMin[0], lut->domainMin[1], lut->domainMin[2], float(lut->size));
        set3(scale, 1.0f / std::max(1e-9f, lut->domainMax[0] - lut->domainMin[0]), 1.0f / std::max(1e-9f, lut->domainMax[1] - lut->domainMin[1]),
             1.0f / std::max(1e-9f, lut->domainMax[2] - lut->domainMin[2]));
    };
    setLut(L.lutBefore, "uLutA", "uLutDomA", "uLutScaleA", kLut3A, kLut1A);
    setLut(L.lutAfter, "uLutB", "uLutDomB", "uLutScaleB", kLut3B, kLut1B);
    setFloat("uLutMix", L.lutMix);

    setInt("uGrade", L.grade ? 1 : 0);
    if (L.grade) {
        set3("uGain", L.gain[0], L.gain[1], L.gain[2]);
        setFloat("uContrast", L.contrast);
        setFloat("uSaturation", L.saturation);
    }
    setInt("uCurves", L.curves ? 1 : 0);
    if (L.curves) {
        std::vector<uint8_t> rgba(256 * 4);
        for (int i = 0; i < 256; ++i) {
            rgba[size_t(i) * 4] = L.curveLut[0][i];
            rgba[size_t(i) * 4 + 1] = L.curveLut[1][i];
            rgba[size_t(i) * 4 + 2] = L.curveLut[2][i];
            rgba[size_t(i) * 4 + 3] = 255;
        }
        gl->glActiveTexture(GL_TEXTURE0 + kScratch);
        if (!curveTex) {
            gl->glGenTextures(1, &curveTex);
            gl->glBindTexture(GL_TEXTURE_2D, curveTex);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        gl->glBindTexture(GL_TEXTURE_2D, curveTex);
        gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        bindTex(kCurve, GL_TEXTURE_2D, curveTex);
    }
    gl->glDrawArrays(GL_TRIANGLES, 0, 3);
    return true;
}

bool GpuPreview::render(const cl::PreviewPlan& plan, uint8_t* rgba, int stride)
{
    Impl& s = *d;
    if (s.failed)
        return false;
    if (plan.w <= 0 || plan.h <= 0 || plan.w > 8192 || plan.h > 8192)
        return false;
    if (!s.ensureContext() || !s.context->makeCurrent(s.surface)) {
        s.failed = true;
        qWarning() << "GPU preview unavailable:" << s.error;
        return false;
    }
    auto* gl = s.gl;
    if (!s.buildCanvas(plan.w, plan.h)) {
        s.failed = true;
        qWarning() << "GPU preview unavailable:" << s.error;
        return false;
    }
    gl->glDisable(GL_BLEND);
    gl->glDisable(GL_DEPTH_TEST);
    gl->glBindVertexArray(s.vao);
    int source = 0, target = 1;
    gl->glBindFramebuffer(GL_FRAMEBUFFER, s.canvasFbo[source]);
    gl->glViewport(0, 0, plan.w, plan.h);
    gl->glClearColor(0, 0, 0, 1);
    gl->glClear(GL_COLOR_BUFFER_BIT);
    for (const cl::PlanLayer& L : plan.layers) {
        if (!s.drawLayer(L, plan.linearBlend, source, target)) {
            s.failed = true;
            return false;
        }
        std::swap(source, target);
    }
    // to 8 bits, then back to system memory (row 0 of the framebuffer is the top of the picture)
    gl->glBindFramebuffer(GL_FRAMEBUFFER, s.finalFbo);
    gl->glViewport(0, 0, plan.w, plan.h);
    gl->glUseProgram(s.copyProgram);
    gl->glActiveTexture(GL_TEXTURE0);
    gl->glBindTexture(GL_TEXTURE_2D, s.canvasTex[source]);
    gl->glUniform1i(gl->glGetUniformLocation(s.copyProgram, "uSrc"), 0);
    gl->glDrawArrays(GL_TRIANGLES, 0, 3);
    gl->glPixelStorei(GL_PACK_ALIGNMENT, 1);
    gl->glPixelStorei(GL_PACK_ROW_LENGTH, stride / 4);
    gl->glReadPixels(0, 0, plan.w, plan.h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    gl->glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    const GLenum err = gl->glGetError();
    if (err != GL_NO_ERROR) {
        s.error = QString("OpenGL error 0x%1").arg(err, 0, 16);
        s.failed = true;
        qWarning() << "GPU preview stopped:" << s.error;
        return false;
    }
    return true;
}

void GpuPreview::Impl::freeAll()
{
    if (!context || !gl)
        return;
    for (Plane& p : planes)
        if (p.tex)
            gl->glDeleteTextures(1, &p.tex);
    for (auto& [id, t] : cachedImages)
        if (t.tex)
            gl->glDeleteTextures(1, &t.tex);
    cachedImages.clear();
    if (scratchImage.tex)
        gl->glDeleteTextures(1, &scratchImage.tex);
    for (auto& [ptr, t] : luts)
        gl->glDeleteTextures(1, &t.tex);
    luts.clear();
    for (int i = 0; i < 2; ++i) {
        if (canvasFbo[i])
            gl->glDeleteFramebuffers(1, &canvasFbo[i]);
        if (canvasTex[i])
            gl->glDeleteTextures(1, &canvasTex[i]);
    }
    if (finalFbo)
        gl->glDeleteFramebuffers(1, &finalFbo);
    if (finalTex)
        gl->glDeleteTextures(1, &finalTex);
    if (curveTex)
        gl->glDeleteTextures(1, &curveTex);
    if (dummy2D)
        gl->glDeleteTextures(1, &dummy2D);
    if (dummy3D)
        gl->glDeleteTextures(1, &dummy3D);
    if (layerProgram)
        gl->glDeleteProgram(layerProgram);
    if (copyProgram)
        gl->glDeleteProgram(copyProgram);
    if (vao)
        gl->glDeleteVertexArrays(1, &vao);
}

void GpuPreview::release()
{
    Impl& s = *d;
    if (!s.context)
        return;
    if (s.context->makeCurrent(s.surface)) {
        s.freeAll();
        s.context->doneCurrent();
    }
    delete s.context;
    s.context = nullptr;
    s.gl = nullptr;
}
