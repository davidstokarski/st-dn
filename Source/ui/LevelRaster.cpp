#include "LevelRaster.h"

namespace stdn
{

namespace
{
    float clamp01 (float v) noexcept { return juce::jmin (1.0f, juce::jmax (0.0f, v)); }
    float smooth01 (float v) noexcept { v = clamp01 (v); return v * v * (3.0f - 2.0f * v); }

    /** Where a component's top left falls between two device pixels, at `scale` device pixels to a px of its own. */
    juce::Point<float> pixelPhase (const juce::Component& c, float scale)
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

    /** Premultiplied 0xAARRGGBB, JUCE's layout on macOS and Windows. */
    inline juce::uint32 pack (float a, float r, float g, float b) noexcept
    {
        return ((juce::uint32) (int) (a * 255.0f + 0.5f) << 24) | ((juce::uint32) (int) (r * 255.0f + 0.5f) << 16)
             | ((juce::uint32) (int) (g * 255.0f + 0.5f) << 8) | (juce::uint32) (int) (b * 255.0f + 0.5f);
    }
    inline juce::uint32 packWhite (float a) noexcept { return (juce::uint32) (int) (a * 255.0f + 0.5f) * 0x01010101u; }

    /** Rounds down, to a thousandth, also a little below 0; unlike std::floor in a loop that works on several values at once everywhere. */
    inline int rowOf (float y) noexcept { return (int) (y + 4096.0f) - 4096; }

    constexpr int blockWidth = 32;   // px

    /** Running mean over 2 r + 1 columns. */
    void boxColumns (std::vector<float>& v, int r, std::vector<float>& scratch)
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
    void spreadColumns (std::vector<float>& v, int back, int ahead, std::vector<float>& scratch)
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

//==============================================================================
bool LevelRaster::Layout::operator== (const Layout& o) const noexcept
{
    auto same = [] (float a, float b) { return juce::exactlyEqual (a, b); };
    return area == o.area && same (zeroY, o.zeroY) && same (pxPerDb, o.pxPerDb) && same (rangeDb, o.rangeDb) && same (fadeFrom, o.fadeFrom)
        && same (waterY, o.waterY) && same (leftFade, o.leftFade) && same (rightFade, o.rightFade) && same (unit, o.unit) && same (columnPx, o.columnPx)
        && outputThreads == o.outputThreads && waterThreads == o.waterThreads && noiseThreads == o.noiseThreads
        && same (gridStepDb, o.gridStepDb) && noise == o.noise;
}

void LevelRaster::set (const st::HistoryReader& r, double pos, double flow, double fpp, const Layout& l)
{
    const bool sameLayout = l == layout;
    if (reader == &r && juce::exactlyEqual (pos, position) && juce::exactlyEqual (flow, flowed) && juce::exactlyEqual (fpp, framesPerPixel) && sameLayout) return;
    if (l.area != layout.area) columns = 0;
    reader = &r;
    position = pos;
    flowed = flow;
    framesPerPixel = fpp;
    layout = l;
    dirty = true;
    stillDirty |= ! sameLayout;
}

void LevelRaster::prepare (juce::Graphics& g, const juce::Component& owner)
{
    const float wanted = juce::jlimit (1.0f, 2.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    const auto where = pixelPhase (owner, wanted);
    if (columns == 0 || std::abs (wanted - scale) > 0.001f || where != phase)
    {
        scale = wanted;
        phase = where;
        const auto device = (layout.area * scale + phase).getSmallestIntegerContainer();
        origin = device.getPosition();
        columns = juce::jmax (2, device.getWidth());
        rows = juce::jmax (1, device.getHeight());
        still = image = {};
        const auto w = (size_t) columns, h = (size_t) rows;
        for (auto* v : { &in, &out, &removed, &edge, &gridEdge, &top, &low, &presence, &lineOn, &threadOn, &softOut, &softTop, &softLow,
                         &lift, &line, &glowRow[0], &glowRow[1], &glowMix })
            v->assign (w, 0.0f);
        padded.assign (w + 4, 0.0f);
        for (auto* v : { &rowFade, &covers }) v->assign (h, 0.0f);
        for (auto* r : { &above, &below }) r->shown.assign (h, 0.0f);

        glowCell = 3.0f * layout.unit * scale;   // the glow is blurred by two of these
        glowW = (int) std::ceil ((float) columns / glowCell) + 1;
        glowIndex.assign (w, 0);
        const float step = 1.0f / glowCell;
        for (size_t x = 0; x < w; ++x)
        {
            const float c = juce::jmax (0.0f, ((float) x + 0.5f) * step - 0.5f);
            glowIndex[x] = juce::jmin (glowW - 2, (int) c);
            glowMix[x] = c - (float) glowIndex[x];
        }
        blocks.assign ((size_t) ((columns + blockWidth - 1) / blockWidth), {});
        for (size_t b = 0; b < blocks.size(); ++b)
        {
            blocks[b].x = (int) b * blockWidth;
            blocks[b].width = juce::jmin (blockWidth, columns - blocks[b].x);
        }
        dirty = stillDirty = true;
    }
    if (stillDirty) renderStill();
    if (dirty) render();
    dirty = stillDirty = false;
}

void LevelRaster::drawAt (juce::Graphics& g, const juce::Image& picture, int row) const
{
    juce::Graphics::ScopedSaveState state (g);
    g.addTransform (juce::AffineTransform::translation ((float) origin.x - phase.x, (float) (origin.y + row) - phase.y).scaled (1.0f / scale));
    g.setOpacity (1.0f);
    g.drawImageAt (picture, 0, 0);
}

void LevelRaster::draw (juce::Graphics& g, const juce::Component& owner)
{
    if (reader == nullptr || layout.area.isEmpty()) return;
    prepare (g, owner);
    drawAt (g, still, 0);
    drawAt (g, image, imageTop);
}

bool LevelRaster::sample()
{
    const int w = columns;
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
void LevelRaster::shapeNoise()
{
    const int w = columns;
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

void LevelRaster::renderGlow()
{
    const int w = columns;
    float first = (float) rows, deepest = 0.0f;
    int firstOn = w, lastOn = -1;
    for (int x = 0; x < w; ++x)
        if (const auto i = (size_t) x; lineOn[i] > 0.0f)
        {
            first = juce::jmin (first, top[i]);
            deepest = juce::jmax (deepest, top[i]);
            firstOn = juce::jmin (firstOn, x);
            lastOn = x;
        }
    glowH = 0;
    if (deepest <= 0.0f) return;
    glowH = juce::jlimit (1, (int) std::ceil ((float) rows / glowCell) + 1, (int) std::ceil (deepest / glowCell) + 7);
    const auto across = (size_t) glowW, cells = across * (size_t) glowH;
    glow.assign (cells, 0.0f);
    glowScratch.assign (cells + across, 0.0f);   // one more row, always empty

    // a wide stroke along the line at low resolution ...
    strokeFrom.assign (across, glowH);
    strokeTo.assign (across, -1);
    auto column = [&] (int c) { return (size_t) juce::jlimit (0, w - 1, (int) (((float) c + 0.5f) * glowCell)); };
    for (int c = 0; c < glowW; ++c)
    {
        const float strength = 0.6f * lineOn[column (c)];
        if (strength <= 0.0f) continue;
        const float yc = top[column (c)] / glowCell, half0 = 0.5f * (yc + top[column (c - 1)] / glowCell), half1 = 0.5f * (yc + top[column (c + 1)] / glowCell);
        const float lo = juce::jmin (yc, half0, half1) - 1.5f, hi = juce::jmax (yc, half0, half1) + 1.5f;   // the stretch of the line in this column
        const float stretch = std::sqrt (1.0f + juce::square (half1 - half0));
        const int y0 = juce::jmax (0, (int) (lo - 0.5f)), y1 = juce::jmin (glowH - 1, (int) (hi + 0.5f));
        for (int y = y0; y <= y1; ++y)
        {
            const float at = (float) y + 0.5f;
            glow[(size_t) y * across + (size_t) c] = strength * clamp01 (juce::jmin (1.5f - std::abs (at - yc) / stretch, at - lo, hi - at));
        }
        strokeFrom[(size_t) c] = y0;
        strokeTo[(size_t) c] = y1;
    }

    // ... blurred with two boxes of five cells, where there is any
    constexpr int r = 2, reach = 2 * r;
    constexpr float share = 1.0f / (float) (2 * r + 1);
    glowFirst = juce::jlimit (0, glowH - 1, (int) (first / glowCell) - 2 * r - 2);
    const int c0 = juce::jmax (0, (int) ((float) firstOn / glowCell) - reach - 2), c1 = juce::jmin (glowW, (int) ((float) lastOn / glowCell) + reach + 3);
    scratch.resize (across + 2 * (size_t) r);
    for (int pass = 0; pass < 2; ++pass)
    {
        for (int y = glowFirst; y < glowH; ++y)
        {
            const float* s = &glow[(size_t) y * across];
            float* d = &glowScratch[(size_t) y * across];
            float* wide = scratch.data();                 // the row with its ends repeated: no limits to look at below
            for (int k = 0; k < r; ++k) { wide[k] = s[0]; wide[glowW + r + k] = s[glowW - 1]; }
            std::copy (s, s + glowW, wide + r);
            for (int x = c0; x < c1; ++x) d[x] = (wide[x] + wide[x + 1] + wide[x + 2] + wide[x + 3] + wide[x + 4]) * share;
        }
        auto row = [&] (int y) { return &glowScratch[(size_t) (y >= glowFirst && y < glowH ? y : glowH) * across]; };
        for (int y = glowFirst; y < glowH; ++y)
        {
            const float *s0 = row (y - 2), *s1 = row (y - 1), *s2 = row (y), *s3 = row (y + 1), *s4 = row (y + 2);
            float* d = &glow[(size_t) y * across];
            for (int x = c0; x < c1; ++x) d[x] = (s0[x] + s1[x] + s2[x] + s3[x] + s4[x]) * share;
        }
    }
}

/** What stands still: the grid, and the water below the surface. */
void LevelRaster::renderStill()
{
    const auto& t = st::Theme::get();
    const int w = columns;
    const float zero = layout.zeroY, right = layout.area.getRight();
    const float surface = toImageY (layout.waterY), floorY = toImageY (zero + layout.rangeDb * layout.pxPerDb), fadeFrom = toImageY (layout.fadeFrom);
    int evenFrom = w, evenTo = 0;      // columns that are not faded
    for (int x = 0; x < w; ++x)
    {
        const float px = ((float) (origin.x + x) + 0.5f - phase.x) / scale;
        const float shown = juce::jmin (clamp01 ((px - layout.area.getX()) / layout.leftFade), clamp01 ((right - px) / layout.rightFade));
        gridEdge[(size_t) x] = shown;
        if (shown >= 1.0f) { evenFrom = juce::jmin (evenFrom, x); evenTo = x + 1; }
    }
    evenTo = juce::jmax (evenTo, evenFrom);

    above.from = below.from = rows;
    above.to = below.to = -1;
    for (int y = 0; y < rows; ++y)
    {
        const auto i = (size_t) y;
        rowFade[i] = clamp01 ((floorY - (float) y - 0.5f) / (floorY - fadeFrom));
        const float dry = clamp01 (surface - (float) y);      // the share of this row above the surface
        above.shown[i] = dry * rowFade[i];
        below.shown[i] = (1.0f - dry) * rowFade[i];
        for (auto* r : { &above, &below })
            if (r->shown[i] > 0.0f) { r->from = juce::jmin (r->from, y); r->to = y; }
    }

    if (still.isNull()) still = juce::Image (juce::Image::ARGB, w, rows, false);
    juce::Image::BitmapData bd (still, juce::Image::BitmapData::writeOnly);
    const auto water = t.textDim;
    const float wr = water.getFloatRed(), wg = water.getFloatGreen(), wb = water.getFloatBlue();
    const float gridHalf = 0.5f * layout.unit * scale;
    for (int y = 0; y < rows; ++y)
    {
        const float yy = (float) y + 0.5f;
        float grid = 0.0f;
        if (layout.gridStepDb > 0.0f)
            for (float db = 0.0f; db < layout.rangeDb - 0.1f; db += layout.gridStepDb)
                grid = juce::jmax (grid, (db > 0.0f ? 0.035f : 0.1f) * clamp01 (gridHalf + 0.5f - std::abs (yy - toImageY (zero + db * layout.pxPerDb))));
        const float deep = clamp01 ((yy - surface) / juce::jmax (1.0f, floorY - surface));
        const float waterAlpha = below.shown[(size_t) y] * (deep < 0.25f ? juce::jmap (deep * 4.0f, 0.13f, 0.06f) : juce::jmap ((deep - 0.25f) / 0.75f, 0.06f, 0.02f));

        auto* px = reinterpret_cast<juce::uint32*> (bd.getLinePointer (y));
        auto at = [&] (float shown)
        {
            const float c = waterAlpha * shown, under = grid * shown * (1.0f - c);
            return pack (under + c, under + wr * c, under + wg * c, under + wb * c);
        };
        if (grid <= 0.0f && waterAlpha <= 0.0f) { std::fill (px, px + w, 0u); continue; }
        for (int x = 0; x < evenFrom; ++x) px[x] = at (gridEdge[(size_t) x]);
        std::fill (px + evenFrom, px + evenTo, at (1.0f));
        for (int x = evenTo; x < w; ++x) px[x] = at (gridEdge[(size_t) x]);
    }
}

/** Makes room for the rows from `firstRow` down. The picture grows at once and shrinks after a while, in steps. */
void LevelRaster::fitImage (int firstRow)
{
    constexpr int step = 48;
    const int wanted = juce::jlimit (0, rows - 1, firstRow) / step * step;
    roomFor = wanted > imageTop ? roomFor + 1 : 0;
    if (! image.isNull() && wanted >= imageTop && roomFor < 120) return;
    imageTop = wanted;
    roomFor = 0;
    image = juce::Image (juce::Image::ARGB, columns, rows - imageTop, false);
}

/** Where down each block of columns a pixel depends on more than its row. Everything above and below is empty or even. */
void LevelRaster::findBlocks (bool any, float highest)
{
    constexpr float far = 1.0e6f;
    for (auto& b : blocks)
    {
        b = { b.x, b.width };
        b.airFrom = b.noiseFrom = b.noiseSolidFrom = far;
        b.airSolid = any ? -far : far;
        b.noiseTo = b.noiseSolidTo = -far;
        if (! any) continue;
        bool even = true, evenNoise = true;
        float solidFrom = -far, solidTo = far;
        for (int x = b.x; x < b.x + b.width; ++x)
        {
            const auto i = (size_t) x;
            const float soft = 0.5f / softOut[i];
            if (edge[i] > 0.0f) b.airFrom = juce::jmin (b.airFrom, out[i] - soft);
            b.airSolid = juce::jmax (b.airSolid, out[i] + soft);
            even &= edge[i] >= 1.0f;
            evenNoise &= presence[i] >= 1.0f;
            if (presence[i] <= 0.0f) continue;
            b.noiseFrom = juce::jmin (b.noiseFrom, top[i] - 0.5f / softTop[i]);
            b.noiseTo = juce::jmax (b.noiseTo, low[i]);
            solidFrom = juce::jmax (solidFrom, top[i] + 0.5f / softTop[i]);
            solidTo = juce::jmin (solidTo, low[i] - 1.0f / softLow[i]);
        }
        b.airFrom = juce::jmax (b.airFrom, highest - 3.0f);
        if (! even) b.airSolid = far;
        if (evenNoise) { b.noiseSolidFrom = solidFrom; b.noiseSolidTo = solidTo; }

        if (glowH <= 0) continue;
        constexpr int reach = 4;   // of the blur
        const int c0 = juce::jmax (0, glowIndex[(size_t) b.x] - reach), c1 = juce::jmin (glowW - 1, glowIndex[(size_t) (b.x + b.width - 1)] + 1 + reach);
        b.glowFrom = *std::min_element (strokeFrom.begin() + c0, strokeFrom.begin() + c1 + 1) - reach;
        b.glowTo = *std::max_element (strokeTo.begin() + c0, strokeTo.begin() + c1 + 1);
        if (b.glowTo >= 0) b.glowTo += reach;
    }
}

/** Draws a line given as one y per pixel column (all in image px). `across` = its opacity per column, `down` = per row. Level
    stretches take the distance across the line from its slope; where it is steep, the true distance to the pieces around the
    pixel, so edges of any slope come out smooth. */
void LevelRaster::stroke (juce::Image::BitmapData& bd, const std::vector<float>& y, float width, juce::Colour colour, float alpha,
                          const std::vector<float>& across, const Rows& down)
{
    constexpr float visible = 0.77f;     // of 256
    if (256.0f * alpha < visible || down.to < down.from) return;
    const int w = columns, rowStep = bd.lineStride / 4;
    const float half = 0.5f * width, full = juce::jmin (1.0f, width), reach = half + 0.5f;
    const juce::uint32 ink = colour.getARGB() | 0xff000000u;
    const int rowFrom = juce::jmax (imageTop, down.from), rowTo = down.to;
    auto pixels = [&] (int x, int row) { return reinterpret_cast<juce::uint32*> (bd.data + (row - imageTop) * bd.lineStride) + x; };

    // with two more at each end: no limits to look at below
    float* const ys = padded.data() + 2;
    std::copy (y.begin(), y.begin() + w, ys);
    ys[-2] = ys[-1] = ys[0];
    ys[w] = ys[w + 1] = ys[w - 1];

    constexpr int side = 16, many = 1 << 20;
    float level[side], steep[side], perRow[side];
    int first[side], last[side];
    for (int x0 = 0; x0 < w; x0 += side)
    {
        const int n = juce::jmin (side, w - x0);
        const float *v = ys + x0, *shown = across.data() + x0;
        int from = many, to = -many, anySteep = 0;
        for (int i = 0; i < n; ++i)
        {
            const float strength = 256.0f * alpha * shown[i], on = strength < visible ? 0.0f : strength;
            const float lo = juce::jmin (juce::jmin (v[i - 1], v[i]), v[i + 1]), hi = juce::jmax (juce::jmax (v[i - 1], v[i]), v[i + 1]);
            const float slope = 0.5f * (v[i + 1] - v[i - 1]), stretch = std::sqrt (1.0f + slope * slope);
            level[i] = hi - lo > 1.5f ? 0.0f : on;
            steep[i] = hi - lo > 1.5f ? on : 0.0f;
            perRow[i] = 1.0f / stretch;
            first[i] = rowOf (v[i] - reach * stretch - 0.5f);
            last[i] = rowOf (v[i] + reach * stretch - 0.5f) + 1;
        }
        for (int i = 0; i < n; ++i)
        {
            from = juce::jmin (from, level[i] > 0.0f ? first[i] : many);
            to = juce::jmax (to, level[i] > 0.0f ? last[i] : -many);
            anySteep |= steep[i] > 0.0f ? 1 : 0;
        }

        // level: these columns row by row (for some a row is off the line: nothing is added there)
        from = juce::jmax (from, rowFrom);
        to = juce::jmin (to, rowTo);
        if (to - from < 24)
            for (int row = from; row <= to; ++row)
            {
                const float yy = (float) row + 0.5f, here = down.shown[(size_t) row];
                auto* px = pixels (x0, row);
                for (int i = 0; i < n; ++i)
                {
                    const float cover = juce::jmax (0.0f, juce::jmin (full, reach - std::abs (yy - v[i]) * perRow[i])) * here;
                    blend (px[i], ink, (juce::uint32) (int) (level[i] * cover + 0.5f));
                }
            }
        else
            for (int i = 0; i < n; ++i)
                if (level[i] > 0.0f)
                    for (int row = juce::jmax (from, first[i]); row <= juce::jmin (to, last[i]); ++row)
                    {
                        const float cover = juce::jmax (0.0f, juce::jmin (full, reach - std::abs ((float) row + 0.5f - v[i]) * perRow[i])) * down.shown[(size_t) row];
                        blend (*pixels (x0 + i, row), ink, (juce::uint32) (int) (level[i] * cover + 0.5f));
                    }
        if (anySteep == 0) continue;

        // steep: each column by itself, the distance to the four pieces from column i + k - 2 to the next
        for (int i = 0; i < n; ++i)
        {
            if (steep[i] <= 0.0f) continue;
            const float* c = v + i - 2;
            const float lo = juce::jmin (c[1], c[2], c[3]), hi = juce::jmax (c[1], c[2], c[3]);
            const int y0 = juce::jmax (rowFrom, (int) std::floor (lo - reach - 0.5f)), y1 = juce::jmin (rowTo, (int) std::ceil (hi + reach - 0.5f)), count = y1 - y0 + 1;
            if (count <= 0) continue;
            const float d0 = c[1] - c[0], d1 = c[2] - c[1], d2 = c[3] - c[2], d3 = c[4] - c[3];
            const float l0 = 1.0f / (1.0f + d0 * d0), l1 = 1.0f / (1.0f + d1 * d1), l2 = 1.0f / (1.0f + d2 * d2), l3 = 1.0f / (1.0f + d3 * d3);
            const float c0 = c[0], c1 = c[1], c2 = c[2], c3 = c[3], strength = steep[i];
            auto squared = [] (float ox, float oy, float dy, float perLength)
            {
                const float along = clamp01 ((ox + oy * dy) * perLength), a = ox - along, b = oy - along * dy;
                return a * a + b * b;
            };
            const float* here = down.shown.data() + y0;
            float* amount = covers.data();
            for (int k = 0; k < count; ++k)
            {
                const float yy = (float) (y0 + k) + 0.5f;
                const float nearest = juce::jmin (juce::jmin (squared (2.0f, yy - c0, d0, l0), squared (1.0f, yy - c1, d1, l1)),
                                                  juce::jmin (squared (0.0f, yy - c2, d2, l2), squared (-1.0f, yy - c3, d3, l3)));
                amount[k] = strength * juce::jmax (0.0f, juce::jmin (full, reach - std::sqrt (nearest))) * here[k] + 0.5f;
            }
            auto* px = pixels (x0 + i, y0);
            for (int k = 0; k < count; ++k, px += rowStep) blend (*px, ink, (juce::uint32) (int) amount[k]);
        }
    }
}

/** What scrolls by. A pixel of the fills depends on its row alone but for the edges of the shapes, where the glow is and where
    the picture fades out at the sides: only those are computed one by one, in blocks of columns. */
void LevelRaster::render()
{
    const auto& t = st::Theme::get();
    const int w = columns, h = rows;
    const bool any = sample();
    shapeNoise();
    renderGlow();

    const float zero = toImageY (layout.zeroY), floorY = toImageY (layout.zeroY + layout.rangeDb * layout.pxPerDb), surface = toImageY (layout.waterY);
    const float highest = *std::min_element (out.begin(), out.end());
    const int firstRow = juce::jlimit (0, h - 1, juce::jmin (below.from, (int) std::floor (highest) - 4));
    fitImage (firstRow);
    findBlocks (any, highest);

    juce::Image::BitmapData bd (image, juce::Image::BitmapData::writeOnly);
    const auto water = t.textDim, purple = layout.noise;
    const float pr = purple.getFloatRed(), pg = purple.getFloatGreen(), pb = purple.getFloatBlue();
    const float fillTop = toImageY (layout.zeroY + 58.0f * layout.pxPerDb);

    // one glow row stretched to the pixels of a block
    auto stretchRow = [&] (Block& b, int slot, int row)
    {
        if (b.glowHeld[slot] == row) return;
        b.glowHeld[slot] = row;
        float* d = glowRow[slot].data() + b.x;
        if (row >= glowH) { std::fill (d, d + b.width, 0.0f); return; }
        const float *s = &glow[(size_t) row * (size_t) glowW], *mix = glowMix.data() + b.x;
        const int* index = glowIndex.data() + b.x;
        for (int i = 0; i < b.width; ++i) d[i] = s[index[i]] + (s[index[i] + 1] - s[index[i]]) * mix[i];
    };

    for (int y = imageTop; y < h; ++y)
    {
        auto* line0 = reinterpret_cast<juce::uint32*> (bd.getLinePointer (y - imageTop));
        if (y < firstRow) { std::fill (line0, line0 + w, 0u); continue; }
        const auto row = (size_t) y;
        const float yy = (float) y + 0.5f;

        // above the surface: white only
        const float airAlpha = above.shown[row] * 0.55f * juce::jmap (clamp01 ((yy - zero) / juce::jmax (1.0f, surface - zero)), 0.5f, 0.12f);
        const auto evenAir = packWhite (airAlpha);

        // below it: the purple area and its glow
        const float wet = below.shown[row];
        const float fillAlpha = wet * 0.8f * juce::jmap (clamp01 ((yy - fillTop) / (floorY - fillTop)), 0.36f, 0.05f);
        const auto evenNoise = pack (fillAlpha, pr * fillAlpha, pg * fillAlpha, pb * fillAlpha);
        const float glowAt = juce::jmax (0.0f, yy / glowCell - 0.5f), mix = glowAt - std::floor (glowAt);
        const int r0 = (int) glowAt;

        for (auto& b : blocks)
        {
            auto* px = line0 + b.x;
            const int n = b.width;
            const bool air = airAlpha > 0.0f && yy > b.airFrom;
            if (air)
            {
                if (yy >= b.airSolid) std::fill (px, px + n, evenAir);
                else
                {
                    const float *po = out.data() + b.x, *so = softOut.data() + b.x, *e = edge.data() + b.x;
                    for (int i = 0; i < n; ++i) px[i] = packWhite (clamp01 ((yy - po[i]) * so[i] + 0.5f) * airAlpha * e[i]);
                }
            }

            const bool shines = r0 <= b.glowTo && r0 + 1 >= b.glowFrom, filled = yy > b.noiseFrom && yy < b.noiseTo;
            if (wet <= 0.0f || ! (shines || filled))
            {
                if (! air) std::fill (px, px + n, 0u);
                continue;
            }
            if (! shines && ! air && yy >= b.noiseSolidFrom && yy <= b.noiseSolidTo) { std::fill (px, px + n, evenNoise); continue; }

            const float *pt = top.data() + b.x, *ptSoft = softTop.data() + b.x, *pl = low.data() + b.x, *plSoft = softLow.data() + b.x, *pre = presence.data() + b.x;
            auto fill = [&] (int i) { return clamp01 ((yy - pt[i]) * ptSoft[i] + 0.5f) * clamp01 ((pl[i] - yy) * plSoft[i]) * fillAlpha * pre[i]; };
            if (! shines && ! air)
            {
                for (int i = 0; i < n; ++i) { const float p = fill (i); px[i] = pack (p, pr * p, pg * p, pb * p); }
                continue;
            }
            stretchRow (b, r0 & 1, r0);
            stretchRow (b, (r0 + 1) & 1, r0 + 1);
            const float *g0 = glowRow[r0 & 1].data() + b.x, *g1 = glowRow[(r0 + 1) & 1].data() + b.x;
            if (! air)
            {
                for (int i = 0; i < n; ++i)
                {
                    const float f = fill (i), s = (g0[i] + (g1[i] - g0[i]) * mix) * wet, p = s + f - s * f;
                    px[i] = pack (p, pr * p, pg * p, pb * p);
                }
                continue;
            }
            for (int i = 0; i < n; ++i)   // the one row the surface runs through
            {
                const float f = fill (i), s = (g0[i] + (g1[i] - g0[i]) * mix) * wet, p = s + f - s * f, l = (float) (px[i] >> 24) / 255.0f * (1.0f - p);
                px[i] = pack (l + p, l + pr * p, l + pg * p, l + pb * p);
            }
        }
    }

    const float fine = layout.unit * scale;

    // threads of the water; they thin out when the surface is low, so they never crowd into a block
    const float gap = (floorY - surface) / (float) (layout.waterThreads + 1);
    const float calm = clamp01 (gap / (22.8f * fine)), thin = clamp01 (gap / (9.0f * fine));
    const double travelled = flowed / framesPerPixel * (double) scale;   // the waves move along with the history
    for (int k = 1; k <= layout.waterThreads && gap > 0.0f; ++k)
    {
        const float depth = (float) k / (float) (layout.waterThreads + 1), shallow = 1.0f - depth, base = surface + (floorY - surface) * depth;
        const float order = 10.0f * (float) k / (float) layout.waterThreads;
        const double wave = (58.0 + 5.0 * (double) order) * (double) fine, step = 1.0 / wave;
        const double start = std::fmod (travelled / wave, juce::MathConstants<double>::twoPi) + 1.4 * (double) order - step * (double) w;
        double s = std::sin (start), c = std::cos (start);           // turned by `step` from column to column
        const double turnS = std::sin (step), turnC = std::cos (step);
        const float size = shallow * calm * fine;
        for (size_t x = 0; x < (size_t) w; ++x)
        {
            line[x] = base + ((float) s * 2.2f - 13.0f * lift[x]) * size;
            const double next = s * turnC + c * turnS;
            c = c * turnC - s * turnS;
            s = next;
        }
        stroke (bd, line, fine, water, (0.28f - 0.023f * order) * thin, gridEdge, below);
    }
    if (! any) return;

    // what you hear, down to the surface
    stroke (bd, out, 1.5f * fine, t.curve, 0.95f, edge, above);
    static constexpr float airAlpha[] = { 0.3f, 0.22f, 0.16f, 0.1f };
    auto& soft = softOut;   // done with as a softness: now the line without its finest detail
    soft = out;
    boxColumns (soft, juce::jmax (1, juce::roundToInt (2.5f * fine)), scratch);
    for (int k = 1; k <= layout.outputThreads; ++k)
    {
        const float order = 4.0f * (float) k / (float) layout.outputThreads, lean = 0.1f * order;
        for (size_t x = 0; x < soft.size(); ++x) line[x] = soft[x] + (floorY - soft[x]) * lean;
        stroke (bd, line, fine, t.curve, airAlpha[juce::jlimit (0, 3, juce::roundToInt (order) - 1)], edge, above);
    }

    // what is taken away
    if (glowH <= 0 && *std::max_element (threadOn.begin(), threadOn.end()) <= 0.0f) return;
    for (int k = 1; k <= layout.noiseThreads; ++k)
    {
        const float order = 4.0f * (float) k / (float) layout.noiseThreads, part = order * 0.2f;
        for (size_t x = 0; x < top.size(); ++x) line[x] = top[x] + (low[x] - top[x]) * part;
        stroke (bd, line, fine, purple, 0.46f - 0.055f * order, threadOn, below);
    }
    stroke (bd, top, 1.5f * fine, purple, 1.0f, lineOn, below);
}

} // namespace stdn
