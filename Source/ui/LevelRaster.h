#pragma once
#include <st_shell/st_shell.h>

namespace stdn
{

/** A level history in which the threshold is the surface of water.

    Above the surface: the output, one bright line with a soft fill and fainter lines nested below it, cut off at the
    surface. Below it: calm, nearly level threads that rise a little under a loud note; and where noise is taken away,
    the area between input and output in purple, with a glow on its top line and nested threads. The threads are a
    picture of depth, not more data. Everything fades out at the left, at the live (right) edge and at the bottom.

    It writes the pixels itself, column by column, into one image at the display's resolution: the whole picture is a
    function of x, so some twenty soft lines, fills and fades cost a fraction of what stroking paths would. The grid and
    the water stand still and are a picture of their own; of what scrolls by, only the rows that hold something are
    written, and only the edges are computed pixel by pixel (see render). */
class LevelRaster
{
public:
    /** Where things go, in the coordinates of the component that draws it. */
    struct Layout
    {
        juce::Rectangle<float> area;                  // what the image covers; newest at its right edge
        float zeroY = 0.0f, pxPerDb = 1.0f;           // y of 0 dB; px down per dB
        float rangeDb = 96.0f;                        // the bottom of the scale: the threads lean towards it
        float fadeFrom = 0.0f;                        // all but the grid fades out from here to the bottom
        float waterY = 0.0f;                          // the threshold
        float leftFade = 1.0f, rightFade = 1.0f;      // px
        float unit = 1.0f;                            // width of a fine line (px); glow and wave heights follow it
        float columnPx = 2.0f;                        // how many px one point of the lines stands for
        int outputThreads = 4, waterThreads = 10, noiseThreads = 4;   // nested lines besides the main ones
        float gridStepDb = 12.0f;                     // faint lines every so many dB, and at 0 dB (0 = none)
        juce::Colour noise;

        bool operator== (const Layout&) const noexcept;
    };

    /** The history as it stands at display position `position` (absolute frame index, see st::SmoothScroll), with
        `framesPerPixel` frames to a px. The waves of the water have travelled `flowed` frames: as far as the history while
        something scrolls by. Cheap: the pixels are only written when it is drawn, and only once. */
    void set (const st::HistoryReader&, double position, double flowed, double framesPerPixel, const Layout&);

    /** Whether a frame of the history can be seen at all, on a scale down to -rangeDb. */
    static bool shows (const st::LevelHistory::Frame& f, float rangeDb) noexcept { return f.inDb > -rangeDb || f.outDb > -rangeDb || f.grDb < -0.05f; }

    /** `owner` = the component being painted (its place on the pixel grid keeps the fine lines sharp). */
    void draw (juce::Graphics&, const juce::Component& owner);

private:
    const st::HistoryReader* reader = nullptr;
    Layout layout;
    double position = 0.0, flowed = 0.0, framesPerPixel = 1.0;
    bool dirty = true, stillDirty = true;

    juce::Image still;                  // the grid and the water
    juce::Image image;                  // what moves: the rows from `imageTop` down to the bottom
    int columns = 0, rows = 0;          // size of the whole picture
    int imageTop = 0, roomFor = 0;      // (for how many frames the image has been larger than it needs to be)
    float scale = 0.0f;                 // image px per px
    juce::Point<float> phase;           // where the component starts between two device px
    juce::Point<int> origin;            // device px from the component's corner to the picture's

    struct Point { float in, out, removed; };
    std::vector<Point> points, slopes;
    std::vector<float> in, out, removed, edge, gridEdge;         // one per pixel column: y of the levels, dB taken away, fades
    std::vector<float> top, low, presence, lineOn, threadOn;     // the purple area: its edges, and how much is shown
    std::vector<float> softOut, softTop, softLow, lift, line, padded, scratch;
    struct Rows { std::vector<float> shown; int from = 0, to = -1; };   // opacity per pixel row, and the rows where there is any
    Rows above, below;                                           // the surface
    std::vector<float> rowFade, covers;                          // one per pixel row
    std::vector<float> glow, glowScratch, glowRow[2];
    int glowW = 0, glowH = 0, glowFirst = 0;                     // cells; rows above glowFirst are empty
    float glowCell = 1.0f;
    std::vector<int> glowIndex, strokeFrom, strokeTo;            // the cell left of a pixel column; rows of the glow's line per cell column
    std::vector<float> glowMix;                                  // and how far the column is on the way to the next cell

    /** Some columns side by side, and where down the picture there is something to compute in them. */
    struct Block
    {
        int x = 0, width = 0;
        float airFrom = 0.0f, airSolid = 0.0f;                   // the fill below the output begins / is even from here
        float noiseFrom = 0.0f, noiseTo = 0.0f;                  // the purple area, and where it is even
        float noiseSolidFrom = 0.0f, noiseSolidTo = 0.0f;
        int glowFrom = 0, glowTo = -1;                           // cells
        int glowHeld[2] = { -1, -1 };                            // which rows of cells `glowRow` holds here
    };
    std::vector<Block> blocks;

    void prepare (juce::Graphics&, const juce::Component&);
    bool sample();
    void shapeNoise();
    void render();
    void renderStill();
    void renderGlow();
    void findBlocks (bool any, float highest);
    void fitImage (int firstRow);
    void stroke (juce::Image::BitmapData&, const std::vector<float>& y, float width, juce::Colour, float alpha, const std::vector<float>& across,
                 const Rows& down);
    void drawAt (juce::Graphics&, const juce::Image&, int row) const;
    float toImageY (float y) const noexcept { return y * scale + phase.y - (float) origin.y; }
};

} // namespace stdn
