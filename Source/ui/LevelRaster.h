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
    function of x, so some twenty soft lines, fills and fades cost a fraction of what stroking paths would. */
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
        `framesPerPixel` frames to a px. Cheap: the pixels are only written when it is drawn, and only once. */
    void set (const st::HistoryReader&, double position, double framesPerPixel, const Layout&);

    /** `owner` = the component being painted (its place on the pixel grid keeps the fine lines sharp). */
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

} // namespace stdn
