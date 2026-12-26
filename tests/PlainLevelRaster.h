#pragma once
#include "ui/LevelRaster.h"

// The level picture as it was first written: every pixel computed, every frame. LevelRaster draws the same picture with a
// fraction of the work; testPicture compares the two.
namespace plain
{

class PlainLevelRaster
{
public:
    using Layout = stdn::LevelRaster::Layout;
    void set (const st::HistoryReader&, double position, double framesPerPixel, const Layout&);
    void draw (juce::Graphics&, const juce::Component& owner);

private:
    const st::HistoryReader* reader = nullptr;
    Layout layout;
    double position = 0.0, framesPerPixel = 1.0;
    bool dirty = true;

    juce::Image image;
    float scale = 0.0f;                 // image px per px
    juce::Point<float> phase;           // where the component starts between two device px
    juce::Point<int> origin;            // device px from the component's corner to the image's

    struct Point { float in, out, removed; };
    std::vector<Point> points, slopes;
    std::vector<float> in, out, removed, edge, gridEdge;         // one per pixel column: y of the levels, dB taken away, fades
    std::vector<float> top, low, presence, lineOn, threadOn;     // the purple area: its edges, and how much is shown
    std::vector<float> softOut, softTop, softLow, lift, line, scratch;
    std::vector<float> rowFade, above, below;                    // one per pixel row
    std::vector<float> glow, glowScratch, glowRow[2];
    int glowW = 0, glowH = 0;
    float glowCell = 1.0f;

    void prepare (juce::Graphics&, const juce::Component&);
    bool sample();
    void shapeNoise();
    void render();
    void renderGlow();
    float toImageY (float y) const noexcept { return y * scale + phase.y - (float) origin.y; }
};


namespace detail
{
    inline float clamp01 (float v) noexcept { return juce::jmin (1.0f, juce::jmax (0.0f, v)); }
    inline float smooth01 (float v) noexcept { v = clamp01 (v); return v * v * (3.0f - 2.0f * v); }

    /** Where a component's top left falls between two device pixels, at `scale` device pixels to a px of its own. */
    inline juce::Point<float> pixelPhase (const juce::Component& c, float scale)
    {
        auto* window = c.getTopLevelComponent();
        const float own = juce::Component::getApproximateScaleFactorForComponent (&c);
        if (window == nullptr || own <= 0.0f) return {};
        const auto p = window->getLocalPoint (&c, juce::Point<float>()) * (scale / own);
        auto part = [] (float v) { const float f = std::round ((v - std::floor (v)) * 16.0f) / 16.0f; return f >= 1.0f ? 0.0f : f; };
        return { part (p.x), part (p.y) };
    }

    /** An opaque colour laid over a premultiplied pixel with opacity `a` (0..256); two channels at a time. */
    inline void blend (juce::uint32& p, juce::uint32 colour, juce::uint32 a) noexcept
    {
        constexpr juce::uint32 odd = 0x00ff00ffu, half = 0x00800080u;
        const juce::uint32 keep = 256u - a;
        p = ((((colour & odd) * a + (p & odd) * keep + half) >> 8) & odd)
          | (((((colour >> 8) & odd) * a + ((p >> 8) & odd) * keep + half)) & ~odd);
    }

    /** Draws a line given as one y per pixel column (premultiplied ARGB, all in image px). `across` = its opacity per
        column, `down` = per row. Level stretches take the distance across the line from its slope; where it is steep,
        the true distance to the pieces around the pixel, so edges of any slope come out smooth. */
    inline void strokeColumns (juce::Image::BitmapData& bd, const std::vector<float>& y, float width, juce::Colour colour, float alpha,
                        const std::vector<float>& across, const std::vector<float>& down)
    {
        const int w = bd.width, h = bd.height;
        const float half = 0.5f * width, full = juce::jmin (1.0f, width);
        const juce::uint32 ink = colour.getARGB() | 0xff000000u;
        const int rowStep = bd.lineStride / 4;
        auto at = [&] (int x) { return y[(size_t) juce::jlimit (0, w - 1, x)]; };

        for (int x = 0; x < w; ++x)
        {
            const float strength = 256.0f * alpha * across[(size_t) x];
            if (strength < 0.77f) continue;
            const float v[5] = { at (x - 2), at (x - 1), at (x), at (x + 1), at (x + 2) };
            const float lo = juce::jmin (v[1], v[2], v[3]), hi = juce::jmax (v[1], v[2], v[3]);
            const bool steep = hi - lo > 1.5f;

            const float slope = 0.5f * (v[3] - v[1]), perRow = 1.0f / std::sqrt (1.0f + slope * slope);
            const float reach = steep ? half + 0.5f : (half + 0.5f) / perRow;
            const float first = (steep ? lo : v[2]) - reach, last = (steep ? hi : v[2]) + reach;
            const int y0 = juce::jmax (0, (int) std::floor (first - 0.5f)), y1 = juce::jmin (h - 1, (int) std::ceil (last - 0.5f));
            if (y1 < y0) continue;
            auto* px = reinterpret_cast<juce::uint32*> (bd.getPixelPointer (x, y0));
            for (int row = y0; row <= y1; ++row, px += rowStep)
            {
                const float shown = down[(size_t) row];
                if (shown <= 0.0f) continue;
                const float yy = (float) row + 0.5f;
                float off = std::abs (yy - v[2]) * perRow;
                if (steep)
                {
                    float nearest = 1.0e6f;
                    for (int i = 0; i < 4; ++i)   // squared distance to the piece from column x + i - 2 to the next
                    {
                        const float dy = v[i + 1] - v[i], ox = (float) (2 - i), oy = yy - v[i];
                        const float along = clamp01 ((ox + oy * dy) / (1.0f + dy * dy));
                        nearest = juce::jmin (nearest, juce::square (ox - along) + juce::square (oy - along * dy));
                    }
                    off = std::sqrt (nearest);
                }
                const float cover = juce::jmin (full, half + 0.5f - off) * shown;
                if (cover > 0.0f) blend (*px, ink, (juce::uint32) (strength * cover + 0.5f));
            }
        }
    }

    /** Running mean over 2 r + 1 columns. */
    inline void boxColumns (std::vector<float>& v, int r, std::vector<float>& scratch)
    {
        const int n = (int) v.size();
        scratch = v;
        auto at = [&] (int i) { return scratch[(size_t) juce::jlimit (0, n - 1, i)]; };
        float sum = 0.0f;
        for (int i = -r; i <= r; ++i) sum += at (i);
        const float share = 1.0f / (float) (2 * r + 1);
        for (int i = 0; i < n; ++i)
        {
            v[(size_t) i] = sum * share;
            sum += at (i + r + 1) - at (i - r);
        }
    }

    /** Each column takes the largest value from `back` columns before it to `ahead` columns after it. */
    inline void spreadColumns (std::vector<float>& v, int back, int ahead, std::vector<float>& scratch)
    {
        const int n = (int) v.size();
        scratch = v;
        for (int i = 0; i < n; ++i)
        {
            float m = 0.0f;
            for (int k = juce::jmax (0, i - back); k <= juce::jmin (n - 1, i + ahead); ++k) m = juce::jmax (m, scratch[(size_t) k]);
            v[(size_t) i] = m;
        }
    }
}

using namespace detail;

//==============================================================================
inline void PlainLevelRaster::set (const st::HistoryReader& r, double pos, double fpp, const Layout& l)
{
    if (reader == &r && juce::exactlyEqual (pos, position) && juce::exactlyEqual (fpp, framesPerPixel) && l == layout) return;
    if (l.area != layout.area) image = {};
    reader = &r;
    position = pos;
    framesPerPixel = fpp;
    layout = l;
    dirty = true;
}

inline void PlainLevelRaster::prepare (juce::Graphics& g, const juce::Component& owner)
{
    const float wanted = juce::jlimit (1.0f, 2.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    const auto where = pixelPhase (owner, wanted);
    if (image.isNull() || std::abs (wanted - scale) > 0.001f || where != phase)
    {
        scale = wanted;
        phase = where;
        const auto device = (layout.area * scale + phase).getSmallestIntegerContainer();
        origin = device.getPosition();
        const int w = juce::jmax (2, device.getWidth()), h = juce::jmax (1, device.getHeight());
        if (image.isNull() || image.getWidth() != w || image.getHeight() != h) image = juce::Image (juce::Image::ARGB, w, h, false);
        for (auto* v : { &in, &out, &removed, &edge, &gridEdge, &top, &low, &presence, &lineOn, &threadOn, &softOut, &softTop, &softLow,
                         &lift, &line, &glowRow[0], &glowRow[1] })
            v->assign ((size_t) w, 0.0f);
        for (auto* v : { &rowFade, &above, &below }) v->assign ((size_t) h, 0.0f);
        glowCell = 3.0f * layout.unit * scale;   // the glow is blurred by two of these
        glowW = (int) std::ceil ((float) w / glowCell) + 1;
        dirty = true;
    }
    if (dirty) render();
    dirty = false;
}

inline void PlainLevelRaster::draw (juce::Graphics& g, const juce::Component& owner)
{
    if (reader == nullptr || layout.area.isEmpty()) return;
    prepare (g, owner);
    juce::Graphics::ScopedSaveState state (g);
    g.addTransform (juce::AffineTransform::translation ((float) origin.x - phase.x, (float) origin.y - phase.y).scaled (1.0f / scale));
    g.setOpacity (1.0f);
    g.drawImageAt (image, 0, 0);
}

inline bool PlainLevelRaster::sample()
{
    const int w = image.getWidth();
    const auto& a = layout.area;
    points.clear();

    // whole frames to a point, and points at multiples of that (absolute index): the shape never shimmers as it scrolls.
    // At least three (12 ms): mains buzz comes in pulses, and the line shows their level, not the gaps between them.
    const int64_t per = juce::jmax ((int64_t) 3, (int64_t) std::llround (framesPerPixel * (double) layout.columnPx));
    const int64_t newest = juce::jmin ((int64_t) reader->end() - 1, (int64_t) std::floor (position));
    const int64_t oldest = (int64_t) std::floor (position - (double) a.getWidth() * framesPerPixel);
    const int64_t b1 = newest / per;
    const int64_t b0 = juce::jmax (((int64_t) reader->begin() + per - 1) / per, juce::jmax ((int64_t) 0, oldest) / per - 2);
    if (reader->size() >= 2 && newest >= (int64_t) reader->begin())
        for (int64_t b = b0; b <= b1; ++b)
        {
            st::LevelHistory::Frame agg;
            for (int64_t f = b * per; f < (b + 1) * per && f <= newest; ++f)
            {
                const auto& x = reader->at ((uint32_t) f);
                agg.inDb = juce::jmax (agg.inDb, x.inDb);
                agg.outDb = juce::jmax (agg.outDb, x.outDb);
                agg.grDb = st::LevelHistory::strongerGain (agg.grDb, x.grDb);
            }
            auto yOf = [&] (float db) { return toImageY (layout.zeroY + juce::jlimit (-4.0f, layout.rangeDb, -db) * layout.pxPerDb); };
            points.push_back ({ yOf (agg.inDb), yOf (agg.outDb), juce::jmax (0.0f, -agg.grDb) });
        }
    const size_t n = points.size();
    const bool any = n >= 2;

    // a soft curve through the points that never overshoots them (monotone cubic)
    slopes.assign (n, {});
    for (size_t i = 1; i + 1 < n; ++i)
        for (auto m : { &Point::in, &Point::out, &Point::removed })
        {
            const float d0 = points[i].*m - points[i - 1].*m, d1 = points[i + 1].*m - points[i].*m;
            slopes[i].*m = d0 * d1 > 0.0f ? 2.0f * d0 * d1 / (d0 + d1) : 0.0f;
        }

    const float right = a.getRight(), pxPerPoint = (float) ((double) per / framesPerPixel);
    const float none = toImageY (layout.zeroY + layout.rangeDb * layout.pxPerDb);
    for (int x = 0; x < w; ++x)
    {
        const auto i = (size_t) x;
        const float px = ((float) (origin.x + x) + 0.5f - phase.x) / scale;
        gridEdge[i] = juce::jmin (clamp01 ((px - a.getX()) / layout.leftFade), clamp01 ((right - px) / layout.rightFade));
        if (! any)
        {
            in[i] = out[i] = none;
            removed[i] = edge[i] = 0.0f;
            continue;
        }
        const double frame = position - (double) (right - px) * framesPerPixel;
        const float at = (float) (frame / (double) per - 0.5 - (double) b0);
        const float c = juce::jlimit (0.0f, (float) (n - 1), at);
        const size_t k = juce::jmin ((size_t) c, n - 2);
        const float s = c - (float) k, s2 = s * s, s3 = s2 * s;
        const float h0 = 2.0f * s3 - 3.0f * s2 + 1.0f, h1 = s3 - 2.0f * s2 + s, h2 = 1.0f - h0, h3 = s3 - s2;
        auto curve = [&] (float Point::* m) { return h0 * points[k].*m + h1 * slopes[k].*m + h2 * points[k + 1].*m + h3 * slopes[k + 1].*m; };
        in[i] = curve (&Point::in);
        out[i] = curve (&Point::out);
        removed[i] = curve (&Point::removed);
        edge[i] = gridEdge[i] * clamp01 (at * pxPerPoint / 30.0f);   // eases in where a fresh history starts
    }

    // each column shows the stretch of the line halfway to its neighbours: centre it on that, so steep edges end where they should
    for (auto* v : { &in, &out })
    {
        float before = v->front();
        for (size_t i = 0; i < v->size(); ++i)
        {
            const float here = (*v)[i], after = (*v)[juce::jmin (i + 1, v->size() - 1)];
            (*v)[i] = 0.25f * (before + after) + 0.5f * here;
            before = here;
        }
    }
    return any;
}

/** The purple area: between input and output, under the surface only, and only where something is taken away. */
inline void PlainLevelRaster::shapeNoise()
{
    const int w = image.getWidth();
    const float surface = toImageY (layout.waterY), db = layout.pxPerDb * scale;
    for (size_t i = 0; i < in.size(); ++i)
    {
        top[i] = juce::jmax (surface, in[i]);
        low[i] = juce::jmax (top[i], out[i]);
        presence[i] = smooth01 ((removed[i] - 0.05f) / 0.5f);
        lineOn[i] = clamp01 ((in[i] - surface) / db + 1.5f);           // no line along the surface while the input is above it
    }
    // it begins where the input dives under, a moment before the noise is down
    spreadColumns (presence, juce::roundToInt (2.0f * layout.unit * scale), juce::roundToInt (8.0f * layout.unit * scale), scratch);
    spreadColumns (lineOn, juce::roundToInt (1.5f * layout.unit * scale), juce::roundToInt (1.5f * layout.unit * scale), scratch);
    for (size_t i = 0; i < in.size(); ++i)
    {
        const float shown = presence[i] * edge[i];
        presence[i] = shown;
        lineOn[i] *= shown;
        threadOn[i] = shown * clamp01 ((low[i] - top[i]) / (12.0f * layout.unit * scale));
    }

    // a steep edge crosses several rows within one column: spread it over as many
    auto softness = [w] (const std::vector<float>& y, std::vector<float>& s)
    {
        for (int x = 0; x < w; ++x)
            s[(size_t) x] = 1.0f / juce::jmax (1.0f, 0.5f * std::abs (y[(size_t) juce::jmin (w - 1, x + 1)] - y[(size_t) juce::jmax (0, x - 1)]));
    };
    softness (out, softOut);
    softness (top, softTop);
    softness (low, softLow);
    // and towards the output the area fades out, so the fine detail down there has no hard edge
    for (size_t i = 0; i < low.size(); ++i)
        softLow[i] = 1.0f / juce::jmax (1.0f / softLow[i], juce::jmin (16.0f * layout.unit * scale, 0.4f * (low[i] - top[i])));

    // how far a loud note lifts the threads below it
    for (size_t i = 0; i < in.size(); ++i) lift[i] = clamp01 ((surface - in[i]) / (40.0f * db)) * edge[i];
    const int r = juce::jmax (1, juce::roundToInt (5.0f * layout.unit * scale));
    boxColumns (lift, r, scratch);
    boxColumns (lift, r, scratch);
}

inline void PlainLevelRaster::renderGlow()
{
    const int w = image.getWidth();
    float first = (float) image.getHeight(), deepest = 0.0f;
    for (size_t i = 0; i < top.size(); ++i)
        if (lineOn[i] > 0.0f) { first = juce::jmin (first, top[i]); deepest = juce::jmax (deepest, top[i]); }
    glowH = 0;
    if (deepest <= 0.0f) return;
    glowH = juce::jlimit (1, (int) std::ceil ((float) image.getHeight() / glowCell) + 1, (int) std::ceil (deepest / glowCell) + 7);
    const auto cells = (size_t) glowW * (size_t) glowH;
    glow.assign (cells, 0.0f);
    glowScratch.resize (cells);

    // a wide stroke along the line at low resolution ...
    auto column = [&] (int c) { return (size_t) juce::jlimit (0, w - 1, (int) (((float) c + 0.5f) * glowCell)); };
    for (int c = 0; c < glowW; ++c)
    {
        const float yc = top[column (c)] / glowCell, half0 = 0.5f * (yc + top[column (c - 1)] / glowCell), half1 = 0.5f * (yc + top[column (c + 1)] / glowCell);
        const float lo = juce::jmin (yc, half0, half1) - 1.5f, hi = juce::jmax (yc, half0, half1) + 1.5f;   // the stretch of the line in this column
        const float stretch = std::sqrt (1.0f + juce::square (half1 - half0)), strength = 0.6f * lineOn[column (c)];
        for (int y = juce::jmax (0, (int) (lo - 0.5f)); y <= juce::jmin (glowH - 1, (int) (hi + 0.5f)); ++y)
        {
            const float at = (float) y + 0.5f;
            glow[(size_t) y * (size_t) glowW + (size_t) c] = strength * clamp01 (juce::jmin (1.5f - std::abs (at - yc) / stretch, at - lo, hi - at));
        }
    }

    // ... blurred with two boxes of five cells
    constexpr int r = 2;
    constexpr float share = 1.0f / (float) (2 * r + 1);
    const int rows0 = juce::jlimit (0, glowH - 1, (int) (first / glowCell) - 2 * r - 2);
    for (int pass = 0; pass < 2; ++pass)
    {
        for (int y = rows0; y < glowH; ++y)
        {
            const float* s = &glow[(size_t) y * (size_t) glowW];
            float* d = &glowScratch[(size_t) y * (size_t) glowW];
            for (int x = 0; x < glowW; ++x)
            {
                float sum = 0.0f;
                for (int k = -r; k <= r; ++k) sum += s[juce::jlimit (0, glowW - 1, x + k)];
                d[x] = sum * share;
            }
        }
        std::fill (glow.begin(), glow.end(), 0.0f);
        for (int y = rows0; y < glowH; ++y)
            for (int k = juce::jmax (rows0, y - r); k <= juce::jmin (glowH - 1, y + r); ++k)
            {
                const float* s = &glowScratch[(size_t) k * (size_t) glowW];
                float* d = &glow[(size_t) y * (size_t) glowW];
                for (int x = 0; x < glowW; ++x) d[x] += s[x] * share;
            }
    }
}

inline void PlainLevelRaster::render()
{
    const auto& t = st::Theme::get();
    const int w = image.getWidth(), h = image.getHeight();
    const bool any = sample();
    shapeNoise();

    const float zero = toImageY (layout.zeroY), floorY = toImageY (layout.zeroY + layout.rangeDb * layout.pxPerDb);
    const float surface = toImageY (layout.waterY), fadeFrom = toImageY (layout.fadeFrom);
    for (int y = 0; y < h; ++y)
    {
        const auto i = (size_t) y;
        rowFade[i] = clamp01 ((floorY - (float) y - 0.5f) / (floorY - fadeFrom));
        const float dry = clamp01 (surface - (float) y);      // the share of this row above the surface
        above[i] = dry * rowFade[i];
        below[i] = (1.0f - dry) * rowFade[i];
    }
    renderGlow();

    juce::Image::BitmapData bd (image, juce::Image::BitmapData::writeOnly);
    const auto water = t.textDim, purple = layout.noise;
    const float wr = water.getFloatRed(), wg = water.getFloatGreen(), wb = water.getFloatBlue();
    const float pr = purple.getFloatRed(), pg = purple.getFloatGreen(), pb = purple.getFloatBlue();
    const float gridHalf = 0.5f * layout.unit * scale, fillTop = toImageY (layout.zeroY + 58.0f * layout.pxPerDb);
    const float highest = *std::min_element (out.begin(), out.end());
    int rowHeld[2] = { -1, -1 };

    // one glow row stretched to the full width
    auto stretchRow = [&] (int slot, int row)
    {
        if (rowHeld[slot] == row) return;
        rowHeld[slot] = row;
        float* d = glowRow[slot].data();
        if (row >= glowH) { std::fill (glowRow[slot].begin(), glowRow[slot].end(), 0.0f); return; }
        const float* s = &glow[(size_t) row * (size_t) glowW];
        const float step = 1.0f / glowCell;
        for (int x = 0; x < w; ++x)
        {
            const float c = juce::jmax (0.0f, ((float) x + 0.5f) * step - 0.5f);
            const int i = juce::jmin (glowW - 2, (int) c);
            d[x] = s[i] + (s[i + 1] - s[i]) * (c - (float) i);
        }
    };
    auto pack = [] (float a, float r, float g, float b)
    {
        return ((juce::uint32) (int) (a * 255.0f + 0.5f) << 24) | ((juce::uint32) (int) (r * 255.0f + 0.5f) << 16)
             | ((juce::uint32) (int) (g * 255.0f + 0.5f) << 8) | (juce::uint32) (int) (b * 255.0f + 0.5f);
    };

    for (int y = 0; y < h; ++y)
    {
        const float yy = (float) y + 0.5f;
        const auto row = (size_t) y;
        float grid = 0.0f;
        if (layout.gridStepDb > 0.0f)
            for (float db = 0.0f; db < layout.rangeDb - 0.1f; db += layout.gridStepDb)
                grid = juce::jmax (grid, (db > 0.0f ? 0.035f : 0.1f) * clamp01 (gridHalf + 0.5f - std::abs (yy - toImageY (layout.zeroY + db * layout.pxPerDb))));

        auto* px = reinterpret_cast<juce::uint32*> (bd.getLinePointer (y));   // premultiplied 0xAARRGGBB, JUCE's layout on macOS and Windows
        const float *e = edge.data(), *ge = gridEdge.data();

        // above the surface: white only
        const float airAlpha = above[row] * 0.55f * juce::jmap (clamp01 ((yy - zero) / juce::jmax (1.0f, surface - zero)), 0.5f, 0.12f);
        if (airAlpha <= 0.0f || yy < highest - 3.0f)
        {
            if (grid <= 0.0f) std::fill (px, px + w, 0u);
            else for (int x = 0; x < w; ++x) px[x] = (juce::uint32) (int) (grid * ge[x] * 255.0f + 0.5f) * 0x01010101u;
        }
        else
        {
            const float *po = out.data(), *so = softOut.data();
            for (int x = 0; x < w; ++x)
            {
                const float c = clamp01 ((yy - po[x]) * so[x] + 0.5f) * airAlpha * e[x], l = grid * ge[x];
                px[x] = (juce::uint32) (int) ((c + l * (1.0f - c)) * 255.0f + 0.5f) * 0x01010101u;
            }
        }
        if (below[row] <= 0.0f) continue;

        // below it: water, then the purple area and its glow on top
        const float deep = clamp01 ((yy - surface) / juce::jmax (1.0f, floorY - surface));
        const float waterAlpha = below[row] * (deep < 0.25f ? juce::jmap (deep * 4.0f, 0.13f, 0.06f) : juce::jmap ((deep - 0.25f) / 0.75f, 0.06f, 0.02f));
        const float fillAlpha = below[row] * 0.8f * juce::jmap (clamp01 ((yy - fillTop) / (floorY - fillTop)), 0.36f, 0.05f);
        const float glowAt = juce::jmax (0.0f, yy / glowCell - 0.5f), mix = glowAt - std::floor (glowAt);
        const int r0 = (int) glowAt;
        stretchRow (r0 & 1, r0);
        stretchRow ((r0 + 1) & 1, r0 + 1);
        const float *g0 = glowRow[r0 & 1].data(), *g1 = glowRow[(r0 + 1) & 1].data();
        const float *pt = top.data(), *ptSoft = softTop.data(), *pl = low.data(), *plSoft = softLow.data(), *pre = presence.data();
        const bool dry = above[row] > 0.0f;   // the one row the surface runs through
        for (int x = 0; x < w; ++x)
        {
            const float l = dry ? (float) (px[x] >> 24) / 255.0f : grid * ge[x];
            const float c = waterAlpha * ge[x], under = l * (1.0f - c);
            float p = (g0[x] + (g1[x] - g0[x]) * mix) * below[row];
            if (pre[x] > 0.0f)
            {
                const float fill = clamp01 ((yy - pt[x]) * ptSoft[x] + 0.5f) * clamp01 ((pl[x] - yy) * plSoft[x]) * fillAlpha * pre[x];
                p = p + fill - p * fill;
            }
            const float k = 1.0f - p;
            px[x] = pack ((under + c) * k + p, (under + wr * c) * k + pr * p, (under + wg * c) * k + pg * p, (under + wb * c) * k + pb * p);
        }
    }

    const float fine = layout.unit * scale;

    // threads of the water; they thin out when the surface is low, so they never crowd into a block
    const float gap = (floorY - surface) / (float) (layout.waterThreads + 1);
    const float calm = clamp01 (gap / (22.8f * fine)), thin = clamp01 (gap / (9.0f * fine));
    const double travelled = position / framesPerPixel * (double) scale;   // the waves move along with the history
    for (int k = 1; k <= layout.waterThreads && gap > 0.0f; ++k)
    {
        const float depth = (float) k / (float) (layout.waterThreads + 1), shallow = 1.0f - depth, base = surface + (floorY - surface) * depth;
        const float order = 10.0f * (float) k / (float) layout.waterThreads;
        const double wave = (58.0 + 5.0 * (double) order) * (double) fine;
        const float start = (float) std::fmod (travelled / wave, juce::MathConstants<double>::twoPi) + 1.4f * order, step = (float) (1.0 / wave);
        for (int x = 0; x < w; ++x)
            line[(size_t) x] = base + (std::sin (start + step * (float) (x - w)) * 2.2f - 13.0f * lift[(size_t) x]) * shallow * calm * fine;
        strokeColumns (bd, line, fine, water, (0.28f - 0.023f * order) * thin, gridEdge, below);
    }
    if (! any) return;

    // what you hear, down to the surface
    strokeColumns (bd, out, 1.5f * fine, t.curve, 0.95f, edge, above);
    static constexpr float airAlpha[] = { 0.3f, 0.22f, 0.16f, 0.1f };
    auto& soft = softOut;   // done with as a softness: now the line without its finest detail
    soft = out;
    boxColumns (soft, juce::jmax (1, juce::roundToInt (2.5f * fine)), scratch);
    for (int k = 1; k <= layout.outputThreads; ++k)
    {
        const float order = 4.0f * (float) k / (float) layout.outputThreads, lean = 0.1f * order;
        for (size_t x = 0; x < soft.size(); ++x) line[x] = soft[x] + (floorY - soft[x]) * lean;
        strokeColumns (bd, line, fine, t.curve, airAlpha[juce::jlimit (0, 3, juce::roundToInt (order) - 1)], edge, above);
    }

    // what is taken away
    for (int k = 1; k <= layout.noiseThreads; ++k)
    {
        const float order = 4.0f * (float) k / (float) layout.noiseThreads, part = order * 0.2f;
        for (size_t x = 0; x < top.size(); ++x) line[x] = top[x] + (low[x] - top[x]) * part;
        strokeColumns (bd, line, fine, purple, 0.46f - 0.055f * order, threadOn, below);
    }
    strokeColumns (bd, top, 1.5f * fine, purple, 1.0f, lineOn, below);
}

} // namespace plain
