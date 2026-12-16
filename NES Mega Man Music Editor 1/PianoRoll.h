#ifndef PIANOROLL_H
#define PIANOROLL_H

#include <FL/Fl_Widget.H>
#include <vector>
#include <functional>
#include <cstddef>
#include <string>
#include <limits>
// Parsed parameters of one modulator_set instruction.
struct ModulatorSet
{
    int timerChangeRate = 0;
    int directionChangeCount = 0;
    int frameRate = 0;

    std::string envelopeType;
    int envelopeAmount = 0;
    int envelopeInterval = 0;
};

struct PianoRollNote
{
    int key = 0;
    int startBeat = 0; // horizontal start position in pixels
    int duration = 0;  // duration in pixels
    bool isRest = false;
    int channel = 0; // 1 = pulse_1 (blue), 2 = pulse_2 (red), 3 = triangle (green), 4 = noise (gray)
    bool isLoopPoint = false; // Infinite loop/jump marker for loop 0.
    bool isVirtual = false;

    // 原始真实音符在未展开虚拟循环预览的 Notes 数组中的索引。
    // 虚拟音符复制原始音符时会保留该索引。
    // 非音符事件不使用此字段。
    std::size_t sourceNoteIndex =
        (std::numeric_limits<std::size_t>::max)();
    // Original 1-based ASM source line.
    // 0 means the source line is unavailable.
    std::size_t sourceLine = 0;
    bool isTempoMarker = false; // 10x10 marker anchored above the next note.
    int tempoValue = 0; // Numeric value from the ASM tempo command.
    bool isCommandMarker = false; // Display-only marker for other ASM commands.
    std::string commandName;
    std::string commandValue;
    // Resolved modulator_set instruction for a modulator index.
    std::string resolvedModulatorSet;

    // Structured parameters parsed from resolvedModulatorSet.
    ModulatorSet modulatorSet;
    bool hasResolvedModulatorSet = false;
};

class PianoRoll : public Fl_Widget
{
public:
    static constexpr int NUM_KEYS = 96;
    static constexpr int KEY_HEIGHT = 14;
    // Empty piano roll shows one measure; loaded songs expand to fit their notes.
    PianoRoll(int X, int Y, int W, int H);
    void setNotes(const std::vector<PianoRollNote>& notes);
    // Tie Group 音高修正仅用于 Piano Roll 显示。
    // 数组通过 sourceNoteIndex 与真实 ASM 音符对应。
    void setTiePitchDisplayInfo(
        const std::vector<int>& displayKeys)
    {
        tieDisplayKeys_ = displayKeys;
        redraw();
    }
    const std::vector<PianoRollNote>& notes() const { return notes_; }
    void setSelectedChannel(int channel);
    void setViewportWidth(int width);
    void setPlaybackPosition(int position);
    void setPlayheadPinnedToViewport(bool pinned);
    void setSeekCallback(std::function<void(int)> callback) { seekCallback_ = std::move(callback); }
    void setDocumentResetCallback(std::function<void()> callback) { documentResetCallback_ = std::move(callback); }
    void setDocumentUpdatedCallback(std::function<void()> callback) { documentUpdatedCallback_ = std::move(callback); }

protected:
    void draw() override;
    int handle(int event) override;

private:
    bool isBlackKey(int key) const;
    int keyToY(int key) const;
    void drawRows(int visibleLeft, int visibleRight);
    void drawVerticalGrid(int visibleLeft, int visibleRight);
    // Internal overlay layer: paints only the playhead after the static roll.
    void drawPlayheadOverlay(int visibleLeft, int visibleRight);

    std::vector<PianoRollNote> notes_;
    // Tie Group 的显示音高和音高不一致标记。
    // 索引对应 PianoRollNote::sourceNoteIndex。
    // -1 表示该音符没有 Tie Group 显示音高修正。
    std::vector<int> tieDisplayKeys_;
    // Indices sorted by startBeat let narrow playhead damage regions find
    // intersecting notes without scanning the complete note vector each tick.
    std::vector<std::size_t> noteIndicesByStart_;
    int maxNoteSpan_ = 1;
    int viewportWidth_ = 1;
    bool fileLoaded_ = false;
    int selectedChannel_ = -1;
    int playbackPosition_ = -1;
    bool playheadPinnedToViewport_ = false;
    // Fixed screen-space left edge of the Piano Roll viewport (adjacent to keyboard).
    int viewportLeftX_ = 0;
    std::function<void(int)> seekCallback_;
    std::function<void()> documentResetCallback_;
    std::function<void()> documentUpdatedCallback_;
    void updateWidth();
    void rebuildNoteSpatialIndex();
};

#endif
