#include "ProjectFile.h"

#include "engine/Curves.h"
#include "engine/Editing.h"
#include "engine/MediaProbe.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>
#include <map>

namespace projectfile {

namespace {

// ---- writing

QJsonObject paramToJson(const cl::Param& p)
{
    QJsonObject o{{"value", p.value}};
    if (p.animated()) {
        QJsonArray keys;
        for (const cl::Keyframe& k : p.keys) {
            if (k.ease == cl::Ease::Linear)
                keys.append(QJsonArray{k.frame, k.value});
            else
                keys.append(QJsonArray{k.frame, k.value, int(k.ease)});
        }
        o["keys"] = keys;
    }
    return o;
}

// A motion value: a plain number while it is not animated (readable by older versions), an object with keys when it is.
QJsonValue motionToJson(const cl::Param& p)
{
    return p.animated() ? QJsonValue(paramToJson(p)) : QJsonValue(p.value);
}

QString colorText(uint32_t argb)
{
    return QString("#%1").arg(argb, 8, 16, QChar('0')).toUpper();
}

QJsonObject titleToJson(const cl::TitleStyle& t)
{
    return {{"text", QString::fromStdString(t.text)},
            {"font", QString::fromStdString(t.font)},
            {"size", t.size},
            {"bold", t.bold},
            {"italic", t.italic},
            {"color", colorText(t.color)},
            {"outline", t.outline},
            {"outlineColor", colorText(t.outlineColor)},
            {"shadow", t.shadow},
            {"shadowColor", colorText(t.shadowColor)},
            {"box", t.box},
            {"boxColor", colorText(t.boxColor)},
            {"align", t.align},
            {"x", t.x},
            {"y", t.y}};
}

QJsonObject clipToJson(const cl::Clip& c)
{
    QJsonObject o{{"id", c.id},
                  {"start", double(c.start)},
                  {"duration", double(c.duration)},
                  {"sourceIn", c.sourceIn},
                  {"speed", c.speed},
                  {"keepPitch", c.keepPitch},
                  {"reverse", c.reverse},
                  {"frameMode", c.frameMode == cl::FrameMode::OpticalFlow ? "flow" : c.frameMode == cl::FrameMode::Blend ? "blend" : "sample"},
                  {"link", c.linkId},
                  {"opacity", paramToJson(c.opacity)},
                  {"blend", cl::blendModeName(c.blend)},
                  {"fit", c.fit == cl::FitMode::Fill ? "fill" : "fit"},
                  {"scale", motionToJson(c.scale)},
                  {"posX", motionToJson(c.posX)},
                  {"posY", motionToJson(c.posY)},
                  {"volume", paramToJson(c.volume)}};
    if (!c.color.neutral())
        o["color"] = QJsonObject{{"exposure", c.color.exposure},       {"contrast", c.color.contrast},
                                 {"saturation", c.color.saturation},   {"temperature", c.color.temperature},
                                 {"tint", c.color.tint}};
    if (!c.curves.neutral()) {
        auto curveJson = [](const cl::Curve& cv) {
            QJsonArray a;
            for (const cl::CurvePoint& p : cv.points)
                a.append(QJsonArray{p.x, p.y});
            return a;
        };
        o["curves"] = QJsonObject{{"master", curveJson(c.curves.master)}, {"red", curveJson(c.curves.red)},
                                  {"green", curveJson(c.curves.green)}, {"blue", curveJson(c.curves.blue)}};
    }
    if (c.rotation.animated() || c.rotation.value != 0)
        o["rotation"] = motionToJson(c.rotation);
    if (c.speedRamp.animated() || c.speedRamp.value != 1.0)
        o["speedRamp"] = motionToJson(c.speedRamp);
    if (c.reframe.enabled)
        o["autoReframe"] = QJsonObject{{"speed", c.reframe.speed}};
    if (c.stab.enabled)
        o["stabilizer"] = QJsonObject{{"smoothness", c.stab.smoothness}, {"positionOnly", c.stab.positionOnly}, {"autoScale", c.stab.autoScale}};
    if (!(c.nr == cl::NoiseReduction()))
        o["noiseReduction"] = QJsonObject{{"on", c.nr.enabled}, {"reduction", c.nr.reductionDb}, {"sensitivity", c.nr.sensitivity}};
    if (!(c.eq == cl::AudioEq())) {
        QJsonArray bands;
        for (const cl::EqBand& b : c.eq.bands)
            bands.append(QJsonObject{{"on", b.enabled}, {"freq", b.freq}, {"gain", b.gainDb}, {"q", b.q}});
        o["eq"] = bands;
    }
    if (c.lut.active())
        o["lut"] = QJsonObject{{"path", QString::fromStdString(c.lut.path)}, {"intensity", c.lut.intensity},
                               {"after", c.lut.afterGrade}};
    if (c.key.enabled)
        o["chromaKey"] = QJsonObject{{"color", double(c.key.color)}, {"similarity", c.key.similarity},
                                     {"smoothness", c.key.smoothness}, {"spill", c.key.spill}};
    if (c.transition.type != cl::TransitionType::None)
        o["transition"] = QJsonObject{{"type", cl::transitionName(c.transition.type)}, {"frames", double(c.transition.frames)}};
    if (c.title)
        o["title"] = titleToJson(*c.title);
    else
        o["media"] = c.asset->id;
    return o;
}

QJsonObject trackToJson(const cl::Track& t)
{
    QJsonArray clips;
    for (const cl::Clip& c : t.clips)
        clips.append(clipToJson(c));
    return {{"name", QString::fromStdString(t.name)},
            {"locked", t.locked},
            {"hidden", t.hidden},
            {"muted", t.muted},
            {"solo", t.solo},
            {"clips", clips}};
}

// ---- reading

cl::Param paramFromJson(const QJsonValue& v, double fallback)
{
    cl::Param p;
    const QJsonObject o = v.toObject();
    p.value = v.isDouble() ? v.toDouble(fallback) : o.value("value").toDouble(fallback);
    for (const QJsonValue& k : o.value("keys").toArray()) {
        const QJsonArray pair = k.toArray();
        if (pair.size() >= 2)
            p.keys.push_back({pair[0].toDouble(), pair[1].toDouble(), pair.size() >= 3 ? cl::Ease(std::clamp(pair[2].toInt(), 0, 4)) : cl::Ease::Linear});
    }
    std::sort(p.keys.begin(), p.keys.end(), [](const cl::Keyframe& a, const cl::Keyframe& b) { return a.frame < b.frame; });
    return p;
}

uint32_t colorFrom(const QJsonValue& v, uint32_t fallback)
{
    bool ok = false;
    const uint32_t c = v.toString().mid(1).toUInt(&ok, 16);
    return ok ? c : fallback;
}

cl::TitleStyle titleFromJson(const QJsonObject& o)
{
    cl::TitleStyle d, t;
    t.text = o.value("text").toString(QString::fromStdString(d.text)).toStdString();
    t.font = o.value("font").toString(QString::fromStdString(d.font)).toStdString();
    t.size = o.value("size").toDouble(d.size);
    t.bold = o.value("bold").toBool(d.bold);
    t.italic = o.value("italic").toBool(d.italic);
    t.color = colorFrom(o.value("color"), d.color);
    t.outline = o.value("outline").toDouble(d.outline);
    t.outlineColor = colorFrom(o.value("outlineColor"), d.outlineColor);
    t.shadow = o.value("shadow").toBool(d.shadow);
    t.shadowColor = colorFrom(o.value("shadowColor"), d.shadowColor);
    t.box = o.value("box").toBool(d.box);
    t.boxColor = colorFrom(o.value("boxColor"), d.boxColor);
    t.align = o.value("align").toInt(d.align);
    t.x = o.value("x").toDouble(d.x);
    t.y = o.value("y").toDouble(d.y);
    return t;
}

cl::BlendMode blendFrom(const QString& name)
{
    for (cl::BlendMode m : cl::kBlendModes)
        if (name == cl::blendModeName(m))
            return m;
    return cl::BlendMode::Normal;
}

// Offline stand-in built from what the project remembered about the file.
std::shared_ptr<cl::MediaAsset> offlineAsset(const QJsonObject& m)
{
    auto a = std::make_shared<cl::MediaAsset>();
    a->path = m.value("path").toString().toStdString();
    a->name = m.value("name").toString().toStdString();
    a->duration = m.value("duration").toDouble(1.0);
    a->hasVideo = m.value("hasVideo").toBool();
    a->hasAudio = m.value("hasAudio").toBool();
    a->isStill = m.value("isStill").toBool();
    a->width = m.value("width").toInt(1920);
    a->height = m.value("height").toInt(1080);
    a->offline = true;
    return a;
}

} // namespace

bool save(const QString& path, const cl::Project& project, int64_t playhead, QString& error, const QString& originalPath)
{
    const QDir projectDir = QFileInfo(path).absoluteDir();
    QJsonArray media;
    for (const cl::AssetPtr& a : project.assets) {
        const QString file = QString::fromStdString(a->path);
        media.append(QJsonObject{{"id", a->id},
                                 {"path", file},
                                 {"relativePath", projectDir.relativeFilePath(file)},
                                 {"name", QString::fromStdString(a->name)},
                                 {"duration", a->duration},
                                 {"hasVideo", a->hasVideo},
                                 {"hasAudio", a->hasAudio},
                                 {"isStill", a->isStill},
                                 {"width", a->width},
                                 {"height", a->height}});
    }
    const cl::Sequence& s = project.sequence;
    QJsonArray video, audio, markers;
    for (const cl::Marker& m : s.markers)
        markers.append(QJsonObject{{"id", m.id}, {"frame", double(m.frame)}, {"name", QString::fromStdString(m.name)}, {"color", m.color}});
    for (const cl::Track& t : s.videoTracks)
        video.append(trackToJson(t));
    for (const cl::Track& t : s.audioTracks)
        audio.append(trackToJson(t));
    QJsonObject root{{"app", "CineLens"},
                     {"formatVersion", kFormatVersion},
                     {"name", QString::fromStdString(project.name)},
                     {"media", media},
                     {"playhead", double(playhead)},
                     {"sequence", QJsonObject{{"configured", s.configured},
                                              {"width", s.width},
                                              {"height", s.height},
                                              {"fps", QJsonArray{double(s.fps.num), double(s.fps.den)}},
                                              {"sampleRate", s.sampleRate},
                                              {"nextClipId", s.nextClipId},
                                              {"nextLinkId", s.nextLinkId},
                                              {"defaultFit", s.defaultFit == cl::FitMode::Fill ? "fill" : "fit"},
                                             {"linearBlend", s.linearBlend},
                                             {"hdrReferenceWhite", s.hdrReferenceWhite},
                                              {"markIn", double(s.markIn)},
                                              {"markOut", double(s.markOut)},
                                              {"markers", markers},
                                              {"nextMarkerId", s.nextMarkerId},
                                              {"videoTracks", video},
                                              {"audioTracks", audio}}}};
    if (!originalPath.isEmpty())
        root["originalPath"] = originalPath;

    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        error = f.errorString();
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        error = f.errorString();
        return false;
    }
    return true;
}

bool load(const QString& path, Loaded& out, QString& error, const LocateFn& locate)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        error = f.errorString();
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseError);
    if (doc.isNull() || doc.object().value("app").toString() != "CineLens") {
        error = parseError.error != QJsonParseError::NoError ? parseError.errorString() : "This is not a CineLens project.";
        return false;
    }
    const QJsonObject root = doc.object();
    if (root.value("formatVersion").toInt() > kFormatVersion) {
        error = "This project was saved by a newer version of CineLens.";
        return false;
    }
    const QDir projectDir = QFileInfo(path).absoluteDir();
    cl::Project& project = out.project;

    // Media: as saved, then next to the project, then wherever the user points.
    std::map<int, cl::AssetPtr> byId;
    for (const QJsonValue& v : root.value("media").toArray()) {
        const QJsonObject m = v.toObject();
        QString file = m.value("path").toString();
        if (!QFileInfo::exists(file)) {
            const QString nearby = projectDir.absoluteFilePath(m.value("relativePath").toString());
            const QString sameName = projectDir.absoluteFilePath(m.value("name").toString());
            if (QFileInfo::exists(nearby))
                file = nearby;
            else if (QFileInfo::exists(sameName))
                file = sameName;
            else if (locate)
                file = locate(file);
        }
        std::shared_ptr<cl::MediaAsset> asset;
        std::string probeError;
        if (!file.isEmpty() && QFileInfo::exists(file))
            asset = cl::probeMedia(QFileInfo(file).absoluteFilePath().toStdString(), probeError);
        if (!asset) {
            asset = offlineAsset(m);
            out.offline << m.value("path").toString();
        }
        asset->id = m.value("id").toInt();
        project.nextAssetId = std::max(project.nextAssetId, asset->id + 1);
        project.assets.push_back(asset);
        byId[asset->id] = asset;
    }

    const QJsonObject so = root.value("sequence").toObject();
    cl::Sequence& s = project.sequence;
    s.configured = so.value("configured").toBool();
    s.width = so.value("width").toInt(1920);
    s.height = so.value("height").toInt(1080);
    const QJsonArray fps = so.value("fps").toArray();
    if (fps.size() == 2 && fps[0].toDouble() > 0 && fps[1].toDouble() > 0)
        s.fps = {int64_t(fps[0].toDouble()), int64_t(fps[1].toDouble())};
    s.sampleRate = so.value("sampleRate").toInt(48000);
    s.nextClipId = so.value("nextClipId").toInt(1);
    s.nextLinkId = so.value("nextLinkId").toInt(1);
    s.defaultFit = so.value("defaultFit").toString() == "fill" ? cl::FitMode::Fill : cl::FitMode::Fit;
    s.linearBlend = so.value("linearBlend").toBool(false);
    s.hdrReferenceWhite = so.value("hdrReferenceWhite").toBool(false);
    s.markIn = int64_t(so.value("markIn").toDouble(-1));
    s.markOut = int64_t(so.value("markOut").toDouble(-1));
    for (const QJsonValue& mv : so.value("markers").toArray()) {
        const QJsonObject mo = mv.toObject();
        cl::Marker m;
        m.id = mo.value("id").toInt();
        m.frame = std::max<int64_t>(0, int64_t(mo.value("frame").toDouble()));
        m.name = mo.value("name").toString().toStdString();
        m.color = std::clamp(mo.value("color").toInt(), 0, cl::kMarkerColors - 1);
        s.markers.push_back(std::move(m));
    }
    std::sort(s.markers.begin(), s.markers.end(), [](const cl::Marker& a, const cl::Marker& b) { return a.frame < b.frame; });
    for (const cl::Marker& m : s.markers)
        s.nextMarkerId = std::max(s.nextMarkerId, m.id + 1);
    s.nextMarkerId = std::max(s.nextMarkerId, so.value("nextMarkerId").toInt(1));
    project.name = root.value("name").toString().toStdString();

    auto readTracks = [&](const QJsonArray& arr, cl::TrackType type) {
        std::vector<cl::Track> tracks;
        for (const QJsonValue& tv : arr) {
            const QJsonObject to = tv.toObject();
            cl::Track t;
            t.type = type;
            t.name = to.value("name").toString().toStdString();
            t.locked = to.value("locked").toBool();
            t.hidden = to.value("hidden").toBool();
            t.muted = to.value("muted").toBool();
            t.solo = to.value("solo").toBool();
            for (const QJsonValue& cv : to.value("clips").toArray()) {
                const QJsonObject co = cv.toObject();
                cl::Clip c;
                c.id = co.value("id").toInt();
                if (co.contains("title")) {
                    c.asset = cl::edit::titleAsset();
                    c.title = std::make_shared<cl::TitleStyle>(titleFromJson(co.value("title").toObject()));
                } else {
                    auto it = byId.find(co.value("media").toInt());
                    if (it == byId.end())
                        continue; // clip of media that is not in the project: drop it
                    c.asset = it->second;
                }
                c.start = int64_t(co.value("start").toDouble());
                c.duration = std::max<int64_t>(1, int64_t(co.value("duration").toDouble()));
                c.sourceIn = co.value("sourceIn").toDouble();
                c.speed = co.value("speed").toDouble(1.0);
                c.keepPitch = co.value("keepPitch").toBool(true);
                c.reverse = co.value("reverse").toBool(false);
                c.linkId = co.value("link").toInt();
                c.opacity = paramFromJson(co.value("opacity"), 1.0);
                c.blend = blendFrom(co.value("blend").toString());
                c.fit = co.value("fit").toString() == "fill" ? cl::FitMode::Fill : cl::FitMode::Fit;
                if (const QJsonObject tr = co.value("transition").toObject(); !tr.isEmpty())
                    for (cl::TransitionType tt : cl::kTransitionTypes)
                        if (tr.value("type").toString() == cl::transitionName(tt))
                            c.transition = {tt, int64_t(tr.value("frames").toDouble())};
                if (const QJsonObject col = co.value("color").toObject(); !col.isEmpty()) {
                    c.color.exposure = col.value("exposure").toDouble(0);
                    c.color.contrast = col.value("contrast").toDouble(0);
                    c.color.saturation = col.value("saturation").toDouble(100);
                    c.color.temperature = col.value("temperature").toDouble(0);
                    c.color.tint = col.value("tint").toDouble(0);
                }
                if (const QJsonObject cs = co.value("curves").toObject(); !cs.isEmpty()) {
                    auto readCurve = [](const QJsonValue& v) {
                        cl::Curve cv;
                        cv.points.clear();
                        for (const QJsonValue& pv : v.toArray()) {
                            const QJsonArray pair = pv.toArray();
                            if (pair.size() == 2)
                                cv.points.push_back({pair[0].toDouble(), pair[1].toDouble()});
                        }
                        return cl::normalizedCurve(cv);
                    };
                    c.curves.master = readCurve(cs.value("master"));
                    c.curves.red = readCurve(cs.value("red"));
                    c.curves.green = readCurve(cs.value("green"));
                    c.curves.blue = readCurve(cs.value("blue"));
                }
                if (const QJsonObject ar = co.value("autoReframe").toObject(); !ar.isEmpty()) {
                    c.reframe.enabled = true;
                    c.reframe.speed = std::clamp(ar.value("speed").toInt(1), 0, 2);
                }
                if (const QJsonObject st = co.value("stabilizer").toObject(); !st.isEmpty()) {
                    c.stab.enabled = true;
                    c.stab.smoothness = std::clamp(st.value("smoothness").toDouble(50), 0.0, 100.0);
                    c.stab.positionOnly = st.value("positionOnly").toBool(false);
                    c.stab.autoScale = st.value("autoScale").toBool(true);
                }
                if (const QJsonObject nr = co.value("noiseReduction").toObject(); !nr.isEmpty()) {
                    c.nr.enabled = nr.value("on").toBool(false);
                    c.nr.reductionDb = std::clamp(nr.value("reduction").toDouble(12), 0.0, 40.0);
                    c.nr.sensitivity = std::clamp(nr.value("sensitivity").toDouble(0), -10.0, 10.0);
                }
                if (const QJsonArray eq = co.value("eq").toArray(); eq.size() == cl::kEqBands) {
                    for (int i = 0; i < cl::kEqBands; ++i) {
                        const QJsonObject b = eq[i].toObject();
                        cl::EqBand& band = c.eq.bands[i];
                        band.enabled = b.value("on").toBool(false);
                        band.freq = std::clamp(b.value("freq").toDouble(band.freq), 20.0, 20000.0);
                        band.gainDb = std::clamp(b.value("gain").toDouble(0), -cl::kEqMaxGainDb, cl::kEqMaxGainDb);
                        band.q = std::clamp(b.value("q").toDouble(band.q), 0.1, 10.0);
                    }
                }
                if (const QJsonObject lo = co.value("lut").toObject(); !lo.isEmpty()) {
                    c.lut.path = lo.value("path").toString().toStdString();
                    c.lut.intensity = lo.value("intensity").toDouble(100);
                    c.lut.afterGrade = lo.value("after").toBool(false);
                }
                if (const QJsonObject ck = co.value("chromaKey").toObject(); !ck.isEmpty()) {
                    c.key.enabled = true;
                    c.key.color = uint32_t(ck.value("color").toDouble(double(0xFF00FF00u)));
                    c.key.similarity = ck.value("similarity").toDouble(40);
                    c.key.smoothness = ck.value("smoothness").toDouble(10);
                    c.key.spill = ck.value("spill").toDouble(50);
                }
                {
                    const QString mode = co.value("frameMode").toString();
                    c.frameMode = mode == "flow" ? cl::FrameMode::OpticalFlow
                                  : (mode == "blend" || co.value("frameBlend").toBool(false)) ? cl::FrameMode::Blend : cl::FrameMode::Sample;
                }
                c.scale = paramFromJson(co.value("scale"), 1.0);
                c.posX = paramFromJson(co.value("posX"), 0.0);
                c.posY = paramFromJson(co.value("posY"), 0.0);
                c.rotation = paramFromJson(co.value("rotation"), 0.0);
                c.speedRamp = paramFromJson(co.value("speedRamp"), 1.0);
                c.volume = paramFromJson(co.value("volume"), 0.0);
                s.nextClipId = std::max(s.nextClipId, c.id + 1);
                s.nextLinkId = std::max(s.nextLinkId, c.linkId + 1);
                t.clips.push_back(std::move(c));
            }
            t.sort();
            tracks.push_back(std::move(t));
        }
        return tracks;
    };
    auto video = readTracks(so.value("videoTracks").toArray(), cl::TrackType::Video);
    auto audio = readTracks(so.value("audioTracks").toArray(), cl::TrackType::Audio);
    if (!video.empty())
        s.videoTracks = std::move(video);
    if (!audio.empty())
        s.audioTracks = std::move(audio);

    out.playhead = int64_t(root.value("playhead").toDouble());
    out.originalPath = root.value("originalPath").toString();
    return true;
}

} // namespace projectfile
