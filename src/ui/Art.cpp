#include "Art.h"
#include <Assets.h>

namespace nyz::ui
{

namespace
{
    constexpr float kPixels = 3.0f; // per design unit in the files

    juce::String resourceName (const juce::String& file)
    {
        for (int i = 0; i < assets::namedResourceListSize; ++i)
            if (file == assets::originalFilenames[i])
                return assets::namedResourceList[i];
        return {};
    }

    juce::String base (const juce::var& path)
    {
        const auto name = path.toString().fromLastOccurrenceOf ("/", false, false);
        return resourceName (name).isNotEmpty() ? name : juce::String();
    }

    /** One dimension of a triangle filter as wide as the reduction. */
    struct Kernel
    {
        Kernel (int from, int to)
        {
            const double step = (double) from / to, reach = std::max (1.0, step);
            for (int i = 0; i < to; ++i)
            {
                const double centre = (i + 0.5) * step - 0.5;
                const int first = std::max (0, (int) std::ceil (centre - reach)), last = std::min (from - 1, (int) std::floor (centre + reach));
                double sum = 0.0;
                std::vector<float> w;
                for (int j = first; j <= last; ++j)
                {
                    const double v = std::max (1.0e-6, 1.0 - std::abs (j - centre) / reach);
                    w.push_back ((float) v);
                    sum += v;
                }
                for (auto& v : w)
                    v /= (float) sum;
                taps.push_back ({ first, std::move (w) });
            }
        }

        struct Taps { int first; std::vector<float> weights; };
        std::vector<Taps> taps;
    };

    /** Scales one cell of premultiplied ARGB pixels. */
    void scaleCell (const juce::Image::BitmapData& in, int sx, int sy, int sw, int sh, juce::Image::BitmapData& out, int dx, int dy, int dw, int dh,
                    const Kernel& kx, const Kernel& ky, std::vector<float>& rows)
    {
        rows.resize ((size_t) (dw * sh * 4));
        for (int y = 0; y < sh; ++y)
        {
            const auto* line = in.getPixelPointer (sx, sy + y);
            auto* r = rows.data() + (size_t) (y * dw * 4);
            for (int x = 0; x < dw; ++x, r += 4)
            {
                const auto& t = kx.taps[(size_t) x];
                float acc[4] {};
                const auto* p = line + (std::ptrdiff_t) t.first * in.pixelStride;
                for (const float w : t.weights)
                {
                    for (int c = 0; c < 4; ++c)
                        acc[c] += w * (float) p[c];
                    p += in.pixelStride;
                }
                std::copy_n (acc, 4, r);
            }
        }
        juce::ignoreUnused (sw);
        for (int y = 0; y < dh; ++y)
        {
            const auto& t = ky.taps[(size_t) y];
            auto* q = out.getPixelPointer (dx, dy + y);
            for (int x = 0; x < dw; ++x, q += out.pixelStride)
            {
                float acc[4] {};
                const float* r = rows.data() + (size_t) ((t.first * dw + x) * 4);
                for (const float w : t.weights)
                {
                    for (int c = 0; c < 4; ++c)
                        acc[c] += w * r[c];
                    r += dw * 4;
                }
                const float alpha = acc[juce::PixelARGB::indexA];
                for (int c = 0; c < 4; ++c)
                    q[c] = (juce::uint8) juce::jlimit (0.0f, 255.0f, (c == juce::PixelARGB::indexA ? acc[c] : std::min (acc[c], alpha)) + 0.5f);
            }
        }
    }
}

struct Art::Job final : juce::ThreadPoolJob
{
    Job (Art& a, juce::String n, int k, int c, int r, juce::Point<float> u) : ThreadPoolJob (n), art (a), name (std::move (n)), key (k), columns (c), rows (r), units (u) {}

    JobStatus runJob() override
    {
        int size = 0;
        const auto* data = assets::getNamedResource (resourceName (name).toRawUTF8(), size);
        auto image = data != nullptr ? juce::ImageFileFormat::loadFrom (data, (size_t) size) : juce::Image();
        if (! image.isValid() || shouldExit())
            return jobHasFinished;
        image = juce::SoftwareImageType().convert (image).convertedToFormat (juce::Image::ARGB);

        const float scale = (float) key / 1000.0f;
        const int sw = image.getWidth() / columns, sh = image.getHeight() / rows;
        const int dw = juce::jmax (1, juce::roundToInt (units.x * scale)), dh = juce::jmax (1, juce::roundToInt (units.y * scale));
        juce::Image out (juce::Image::ARGB, dw * columns, dh * rows, true, juce::SoftwareImageType());
        {
            const juce::Image::BitmapData in (image, juce::Image::BitmapData::readOnly);
            juce::Image::BitmapData to (out, juce::Image::BitmapData::writeOnly);
            const Kernel kx (sw, dw), ky (sh, dh);
            std::vector<float> buffer;
            for (int y = 0; y < rows; ++y)
                for (int x = 0; x < columns; ++x)
                {
                    if (shouldExit())
                        return jobHasFinished;
                    scaleCell (in, x * sw, y * sh, sw, sh, to, x * dw, y * dh, dw, dh, kx, ky, buffer);
                }
        }
        {
            const juce::ScopedLock sl (art.doneLock);
            art.done.push_back ({ name, key, { out, dw, dh, juce::Time::getMillisecondCounter() } });
        }
        art.triggerAsyncUpdate();
        return jobHasFinished;
    }

    Art& art;
    juce::String name;
    int key, columns, rows;
    juce::Point<float> units; // size of one cell
};

Art::Art() : pool (juce::ThreadPoolOptions().withThreadName ("Nyzyna pictures").withNumberOfThreads (juce::jlimit (2, 8, juce::SystemStats::getNumCpus() / 2)))
{
    int size = 0;
    const auto* data = assets::getNamedResource ("layout_json", size);
    layout = juce::JSON::parse (juce::String::fromUTF8 (data, size));

    if (auto* all = layout["sprites"].getDynamicObject())
        for (auto& [key, v] : all->getProperties())
        {
            Sprite s;
            s.picture = base (v["file"]);
            s.glow = v["glow"].toString();
            s.frames = juce::jmax (1, (int) v["frames"]);
            s.columns = juce::jmax (1, (int) v.getProperty ("cols", s.frames));
            s.frame = { 0.0f, 0.0f, (float) v["frame"][0] / kPixels, (float) v["frame"][1] / kPixels };
            s.anchor = { (float) v["anchor"][0] / kPixels, (float) v["anchor"][1] / kPixels };
            sprites[key.toString()] = s;
            if (s.picture.isNotEmpty())
            {
                entries[s.picture].columns = s.columns;
                entries[s.picture].rows = (s.frames + s.columns - 1) / s.columns;
                entries[s.picture].cell = s.frame.getBottomRight();
            }
        }

    if (auto* all = layout["devices"].getDynamicObject())
        for (auto& [key, v] : all->getProperties())
        {
            Device d;
            d.id = key.toString();
            d.title = v["title"].toString();
            d.raw = v;
            const float w = v["size"][0], h = v["size"][1];
            const auto& m = v["margin"];
            d.size = { 0.0f, 0.0f, w, h };
            d.picture = { -(float) m[0], -(float) m[1], (float) m[0] + w + (float) m[2], (float) m[1] + h + (float) m[3] };
            d.image = base (v["image"]);
            d.shadow = base (v["shadow"]);
            d.glow = base (v.hasProperty ("tubeGlow") ? v["tubeGlow"] : v["lineGlow"]);
            if (auto* list = v["controls"].getArray())
                for (auto& c : *list)
                {
                    Control k;
                    k.param = c["param"].toString();
                    k.type = c["type"].toString();
                    k.sprite = c["sprite"].toString();
                    k.label = c["label"].toString();
                    k.pos = { (float) c["x"], (float) c["y"] };
                    k.size = c["size"];
                    k.travel = c["travel"];
                    k.labelDy = c.getProperty ("labelDy", k.labelDy);
                    if (auto* marks = c["marks"].getArray())
                        for (auto& text : *marks)
                            k.marks.add (text.toString());
                    if (auto* states = c["states"].getArray())
                        for (auto& s : *states)
                            k.states.push_back (s);
                    d.controls.push_back (std::move (k));
                }
            if (auto* list = v["speakers"].getArray())
                for (auto& s : *list)
                    d.speakers.push_back ({ { (float) s["x"], (float) s["y"] }, (float) s["r"] });
            for (auto& name : { d.image, d.shadow, d.glow })
                if (name.isNotEmpty())
                    entries[name].cell = d.picture.getBottomRight() - d.picture.getPosition();
            devices[d.id] = std::move (d);
        }
}

Art::~Art()
{
    pool.removeAllJobs (true, 10000);
    cancelPendingUpdate();
}

const Art::Device* Art::device (const juce::String& id) const
{
    const auto i = devices.find (id);
    return i != devices.end() ? &i->second : nullptr;
}

const Art::Sprite* Art::sprite (const juce::String& id) const
{
    const auto i = sprites.find (id);
    return i != sprites.end() ? &i->second : nullptr;
}

juce::Point<float> Art::place (const juce::String& screen, const juce::String& id) const
{
    if (auto* list = layout["screens"][juce::Identifier (screen)].getArray())
        for (auto& e : *list)
            if (e["device"].toString() == id)
                return { (float) e["x"], (float) e["y"] };
    return {};
}

void Art::handleAsyncUpdate()
{
    std::vector<Done> now;
    {
        const juce::ScopedLock sl (doneLock);
        now.swap (done);
    }
    for (auto& d : now)
    {
        auto& e = entries[d.name];
        d.result.image = juce::NativeImageType().convert (d.result.image);
        while (e.sizes.size() > 3) // the window size changed: old ones are no longer needed
        {
            const auto old = std::min_element (e.sizes.begin(), e.sizes.end(), [] (auto& a, auto& b) { return a.second.used < b.second.used; });
            if (d.result.used - old->second.used < 10000)
                break; // the window of another plug-in may show it
            e.requested.erase (old->first);
            e.sizes.erase (old);
        }
        e.sizes[d.key] = d.result;
    }
    ready.sendSynchronousChangeMessage();
}

void Art::finish()
{
    while (pool.getNumJobs() > 0)
        juce::Thread::sleep (2);
    handleAsyncUpdate();
}

void Art::hold (bool h)
{
    if (std::exchange (held, h) && ! h)
        ready.sendChangeMessage(); // everything draws itself again and asks for its pictures
}

const Art::Scaled* Art::find (const juce::String& name, float& scale)
{
    if (name.isEmpty())
        return nullptr;
    auto& e = entries[name];
    const int key = juce::roundToInt (scale * 1000.0f);
    auto i = e.sizes.lower_bound (key);
    if (i == e.sizes.end() || i->first != key)
    {
        if ((! held || e.sizes.empty()) && e.requested.insert (key).second)
            pool.addJob (new Job (*this, name, key, e.columns, e.rows, e.cell), true);
        if (e.sizes.empty())
            return nullptr;
        if (i == e.sizes.end()) // a bigger one looks better than a smaller one
            --i;
        scale = (float) i->first / 1000.0f;
    }
    i->second.used = juce::Time::getMillisecondCounter();
    return &i->second;
}

bool Art::drawPicture (juce::Graphics& g, const juce::String& name, juce::Rectangle<float> area, float opacity)
{
    const float scale = g.getInternalContext().getPhysicalPixelScaleFactor();
    float pixels = scale;
    const auto* s = find (name, pixels);
    if (s == nullptr || opacity <= 0.0f)
        return s != nullptr;
    const juce::Graphics::ScopedSaveState save (g);
    g.setOpacity (opacity);
    const auto snap = [scale] (float v) { return std::round (v * scale) / scale; };
    g.drawImageTransformed (s->image, juce::AffineTransform::scale (1.0f / pixels).translated (snap (area.getX()), snap (area.getY())));
    return true;
}

bool Art::drawSprite (juce::Graphics& g, const juce::String& id, int frame, juce::Point<float> at, float opacity)
{
    const auto* sp = sprite (id);
    if (sp == nullptr)
        return false;
    const float scale = g.getInternalContext().getPhysicalPixelScaleFactor();
    float pixels = scale;
    const auto* s = find (sp->picture, pixels);
    if (s == nullptr || opacity <= 0.0f)
        return s != nullptr;
    frame = juce::jlimit (0, sp->frames - 1, frame);
    const juce::Rectangle<int> cell (frame % sp->columns * s->cellW, frame / sp->columns * s->cellH, s->cellW, s->cellH);
    const juce::Graphics::ScopedSaveState save (g);
    g.setOpacity (opacity);
    const auto snap = [scale] (float v) { return std::round (v * scale) / scale; };
    g.drawImageTransformed (s->image.getClippedImage (cell),
                            juce::AffineTransform::scale (1.0f / pixels).translated (snap (at.x - sp->anchor.x), snap (at.y - sp->anchor.y)));
    return true;
}

} // namespace nyz::ui
