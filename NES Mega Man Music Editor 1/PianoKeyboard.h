#ifndef PIANO_KEYBOARD_H
#define PIANO_KEYBOARD_H

#include <FL/Fl_Widget.H>
#include <vector>
#include <utility>
#include <cstdint>
class KeyboardAudio;

class PianoKeyboard : public Fl_Widget
{
public:
    KeyboardAudio* getKeyboardAudio() const noexcept
    {
        return audio;
    }
    static constexpr int KEYBOARD_WIDTH = 180;
    static constexpr int KEYBOARD_HEIGHT = 1344;

    PianoKeyboard(
        int X,
        int Y,
        int W,
        int H,
        KeyboardAudio* audio = nullptr
    );
    // 时间轴播放期间禁止手动键盘试听。
    void setAudioPreviewEnabled(bool enabled);
    // 1=Pulse 1, 2=Pulse 2, 3=Triangle, 4=Noise。
    void setManualPreviewChannel(int channel);
    void setPlaybackNote(int note, int channel);
    void setPlaybackNotes(const std::vector<std::pair<int, int>>& notes);

    // 时间轴播放专用音频控制，不受手动试听锁定状态影响。
    void playTimelineAudioNote(int note);
    void stopTimelineAudio();
    bool stopTimelineAudioAndWait();
    // 时间轴播放的寄存器日志控制。
    bool beginTimelineRegisterLog();
    void setTimelineRegisterLogRecording(bool enabled);
protected:
    void draw() override;
    int handle(int event) override;

    void resize(int X, int Y, int W, int H) override;

private:
    bool playheadVisible = false;
    static constexpr int TOTAL_NOTES = 96;
    static constexpr int WHITE_KEYS = 56;
    static constexpr int BLACK_KEYS = 40;
    // 实时键盘音频模块，由 main.cpp 管理生命周期。
    KeyboardAudio* audio;
    bool audioPreviewEnabled = true;
    int manualPreviewChannel = 1;
    /*
     * 当前正在被鼠标按住的音符
     *
     * -1 = 没有琴键被按住
     *  0 = C0
     *  1 = C#0
     * ...
     * 95 = B7
     */
    int pressedNote;
    std::vector<std::pair<int, int>> playbackNotes;

    int playbackChannelForNote(int note) const;

    bool isBlackNote(int note) const;

    const char* getWhiteNoteName(int note) const;

    int findNote(int mouseX, int mouseY) const;

    void drawWhiteKeys();

    void drawBlackKeys();

    void drawWhiteKeyName(
        int note,
        int keyY,
        int keyHeight
    );
};

#endif
