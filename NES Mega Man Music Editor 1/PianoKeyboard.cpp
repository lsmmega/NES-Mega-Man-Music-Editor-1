#include "PianoKeyboard.h"
#include "KeyboardAudio.h"
#include <FL/Fl.H>
#include <FL/Fl_Group.H>
#include <FL/fl_draw.H>

#include <cmath>
#include <algorithm>
#include <cstdio>

bool PianoKeyboard::beginTimelineRegisterLog()
{
    return audio && audio->beginRegisterLogSession();
}

void PianoKeyboard::setTimelineRegisterLogRecording(bool enabled)
{
    if (audio)
        audio->setRegisterLogRecording(enabled);
}
void PianoKeyboard::setManualPreviewChannel(int channel)
{
    if (channel < 1 || channel > 4)
        channel = 1;
    if (manualPreviewChannel == channel)
        return;

    // 切换声道前，先释放旧声道的手动试听请求。
    if (audio)
        audio->stopNote(manualPreviewChannel);

    // 防止切换声道后，原先按住的琴键在 FL_RELEASE 时
    // 错误地释放新声道。
    if (pressedNote != -1)
    {
        pressedNote = -1;
        redraw();
    }

    manualPreviewChannel = channel;
}

PianoKeyboard::PianoKeyboard(
    int X,
    int Y,
    int W,
    int H,
    KeyboardAudio* audio
)
    : Fl_Widget(X, Y, W, H),
    audio(audio),
    pressedNote(-1)
{
    box(FL_FLAT_BOX);
}
void PianoKeyboard::playTimelineAudioNote(int note)
{
    if (audio)
        audio->playNote(note);
}

void PianoKeyboard::stopTimelineAudio()
{
    if (audio)
        audio->stopNote();
}
bool PianoKeyboard::stopTimelineAudioAndWait()
{
    if (!audio || !audio->isInitialized())
        return true;

    return audio->stopNoteAndWaitForAudioWorker();
}
void PianoKeyboard::setAudioPreviewEnabled(bool enabled)
{
    if (audioPreviewEnabled == enabled)
        return;

    audioPreviewEnabled = enabled;

    if (!enabled)
    {
        pressedNote = -1;

        if (audio)
            audio->stopNote();

        redraw();
    }
}
void PianoKeyboard::setPlaybackNote(int note, int channel)
{
    std::vector<std::pair<int, int>> notes;
    if (note >= 0 && channel > 0) notes.emplace_back(note, channel);
    setPlaybackNotes(notes);
}

void PianoKeyboard::setPlaybackNotes(const std::vector<std::pair<int, int>>& notes)
{
    if (playbackNotes == notes) return;
    playbackNotes = notes;
    redraw();
}

int PianoKeyboard::playbackChannelForNote(int note) const
{
    // Notes are supplied in priority order: Pulse 1 > Pulse 2 > Triangle > Noise.
    for (const auto& active : playbackNotes)
        if (active.first == note) return active.second;
    return 0;
}

static Fl_Color playbackChannelColor(int channel)
{
    if (channel == 1) return fl_rgb_color(55, 135, 230);
    if (channel == 2) return fl_rgb_color(225, 75, 75);
    if (channel == 3) return fl_rgb_color(55, 175, 95);
    return fl_rgb_color(145, 145, 145);
}

void PianoKeyboard::resize(int X, int Y, int W, int H)
{
    Fl_Widget::resize(
        X,
        Y,
        KEYBOARD_WIDTH,
        KEYBOARD_HEIGHT
    );
}

/*
 * ==========================================================
 * 判断是不是黑键
 * ==========================================================
 *
 * C  C#  D  D#  E  F  F#  G  G#  A  A#  B
 * 0   1  2   3  4  5   6  7   8  9  10  11
 */
bool PianoKeyboard::isBlackNote(int note) const
{
    int pitch = note % 12;

    return pitch == 1 ||   // C#
        pitch == 3 ||   // D#
        pitch == 6 ||   // F#
        pitch == 8 ||   // G#
        pitch == 10;     // A#
}


/*
 * ==========================================================
 * 获取白键音名
 * ==========================================================
 */
const char* PianoKeyboard::getWhiteNoteName(int note) const
{
    static char name[8];

    static const char* noteNames[7] =
    {
        "C",
        "D",
        "E",
        "F",
        "G",
        "A",
        "B"
    };

    int octave = note / 12;
    int pitch = note % 12;

    const char* noteName = "";

    switch (pitch)
    {
    case 0:
        noteName = noteNames[0];
        break;

    case 2:
        noteName = noteNames[1];
        break;

    case 4:
        noteName = noteNames[2];
        break;

    case 5:
        noteName = noteNames[3];
        break;

    case 7:
        noteName = noteNames[4];
        break;

    case 9:
        noteName = noteNames[5];
        break;

    case 11:
        noteName = noteNames[6];
        break;

    default:
        noteName = "";
        break;
    }

    std::snprintf(
        name,
        sizeof(name),
        "%s%d",
        noteName,
        octave
    );

    return name;
}


/*
 * ==========================================================
 * 绘制整个 Piano Keyboard
 * ==========================================================
 */
void PianoKeyboard::draw()
{
    // Clip the moving keyboard to the piano-roll viewport. Without this,
    // FLTK can leave stale pixels above/below the keyboard after vertical
    // scrolling because this widget is a sibling of Fl_Scroll.
    // parent() is keyboardViewport. FLTK drawing coordinates are window-relative,
    // while parent()->h() is only the parent's height. Use the parent's actual
    // bounds so the keyboard is clipped to the same viewport as the piano roll.
    if (!parent()) return;
    const int viewportX = parent()->x();
    const int viewportY = parent()->y();
    const int viewportW = parent()->w();
    const int viewportH = parent()->h();
    if (viewportW <= 0 || viewportH <= 0) return;
    fl_push_clip(viewportX, viewportY, viewportW, viewportH);

    /*
     * 背景
     */
    fl_color(FL_WHITE);

    fl_rectf(
        x(),
        y(),
        w(),
        h()
    );


    /*
     * 白键
     */
    drawWhiteKeys();


    /*
     * 黑键
     *
     * 黑键覆盖在白键上面
     */
    drawBlackKeys();


    /*
     * 最外框
     */
    fl_color(FL_BLACK);

    fl_line_style(
        FL_SOLID,
        3
    );

    fl_rect(
        x(),
        y(),
        w(),
        h()
    );

    fl_line_style(
        FL_SOLID,
        0
    );

    fl_pop_clip();
}


/*
 * ==========================================================
 * 绘制白键
 *
 * 从底部 C0
 * 到顶部 B7
 * ==========================================================
 */
void PianoKeyboard::drawWhiteKeys()
{
    const double whiteKeyHeight =
        static_cast<double>(h()) /
        WHITE_KEYS;

    int whiteIndex = 0;


    for (int note = 0;
        note < TOTAL_NOTES;
        ++note)
    {
        /*
         * 黑键跳过
         */
        if (isBlackNote(note))
            continue;


        /*
         * C0 在最底部
         *
         * B7 在最顶部
         */
        int y1 =
            y() +
            static_cast<int>(
                std::round(
                    h() -
                    (whiteIndex + 1) *
                    whiteKeyHeight
                )
                );


        int y2 =
            y() +
            static_cast<int>(
                std::round(
                    h() -
                    whiteIndex *
                    whiteKeyHeight
                )
                );


        int keyHeight =
            y2 - y1;


        /*
         * 当前鼠标正在按住这个键
         */
        if (playbackChannelForNote(note) != 0)
        {
            fl_color(playbackChannelColor(playbackChannelForNote(note)));
        }
        else if (pressedNote == note)
        {
            /*
             * 白键按下颜色
             */
            fl_color(
                fl_rgb_color(
                    120,
                    190,
                    255
                )
            );
        }
        else
        {
            /*
             * 正常白色
             */
            fl_color(FL_WHITE);
        }


        /*
         * 填充
         */
        fl_rectf(
            x(),
            y1,
            w(),
            keyHeight
        );


        /*
         * 边框
         */
        fl_color(FL_BLACK);

        fl_rect(
            x(),
            y1,
            w(),
            keyHeight
        );


        /*
         * 音名
         */
        drawWhiteKeyName(
            note,
            y1,
            keyHeight
        );


        ++whiteIndex;
    }
}


/*
 * ==========================================================
 * 绘制黑键
 * ==========================================================
 */
void PianoKeyboard::drawBlackKeys()
{
    const double whiteKeyHeight =
        static_cast<double>(h()) /
        WHITE_KEYS;


    const int blackKeyWidth =
        static_cast<int>(
            w() * 0.68
            );


    const int blackKeyHeight =
        static_cast<int>(
            whiteKeyHeight * 0.62
            );


    for (int note = 0;
        note < TOTAL_NOTES;
        ++note)
    {
        /*
         * 白键跳过
         */
        if (!isBlackNote(note))
            continue;


        /*
         * 计算这个黑键之前有多少个白键
         */
        int whiteIndex = 0;

        for (int n = 0;
            n < note;
            ++n)
        {
            if (!isBlackNote(n))
                ++whiteIndex;
        }


        /*
         * 白键之间的边界
         *
         * 因为键盘是倒过来的，
         * 所以这里需要从底部计算。
         */
        int boundaryY =
            y() +
            static_cast<int>(
                std::round(
                    h() -
                    whiteIndex *
                    whiteKeyHeight
                )
                );


        /*
         * 黑键垂直居中在白键交界处
         */
        int blackY =
            boundaryY -
            blackKeyHeight / 2;


        /*
         * 防止超出顶部
         */
        if (blackY < y())
        {
            blackY = y();
        }


        /*
         * 防止超出底部
         */
        if (blackY + blackKeyHeight >
            y() + h())
        {
            blackY =
                y() +
                h() -
                blackKeyHeight;
        }


        /*
         * 当前鼠标正在按住这个黑键
         */
        if (playbackChannelForNote(note) != 0)
        {
            fl_color(playbackChannelColor(playbackChannelForNote(note)));
        }
        else if (pressedNote == note)
        {
            /*
             * 黑键按下颜色
             */
            fl_color(
                fl_rgb_color(
                    255,
                    150,
                    70
                )
            );
        }
        else
        {
            /*
             * 正常黑色
             */
            fl_color(FL_BLACK);
        }


        /*
         * 黑键
         */
        fl_rectf(
            x(),
            blackY,
            blackKeyWidth,
            blackKeyHeight
        );


        /*
         * 黑键边框
         */
        fl_color(FL_BLACK);

        fl_rect(
            x(),
            blackY,
            blackKeyWidth,
            blackKeyHeight
        );


        /*
         * 黑键不显示音名
         */
    }
}


/*
 * ==========================================================
 * 绘制白键音名
 * ==========================================================
 */
void PianoKeyboard::drawWhiteKeyName(
    int note,
    int keyY,
    int keyHeight)
{
    if (keyHeight < 9)
        return;


    fl_font(
        FL_HELVETICA,
        14
    );


    /*
     * 当前白键被按下
     */
    if (pressedNote == note)
    {
        fl_color(
            fl_rgb_color(
                30,
                60,
                100
            )
        );
    }
    else
    {
        fl_color(FL_BLACK);
    }


    const char* name =
        getWhiteNoteName(note);


    /*
     * 音名放在右侧
     */
    fl_draw(
        name,
        x() + w() - 30,
        keyY + keyHeight / 2 + 3
    );
}


/*
 * ==========================================================
 * 根据鼠标位置寻找琴键
 * ==========================================================
 */
int PianoKeyboard::findNote(
    int mouseX,
    int mouseY) const
{
    const double whiteKeyHeight =
        static_cast<double>(h()) /
        WHITE_KEYS;


    const int blackKeyWidth =
        static_cast<int>(
            w() * 0.68
            );


    const int blackKeyHeight =
        static_cast<int>(
            whiteKeyHeight * 0.62
            );


    /*
     * ======================================================
     * 第一优先级：黑键
     * ======================================================
     *
     * 因为黑键覆盖白键，
     * 所以必须先检测黑键。
     */
    for (int note = 0;
        note < TOTAL_NOTES;
        ++note)
    {
        if (!isBlackNote(note))
            continue;


        int whiteIndex = 0;


        for (int n = 0;
            n < note;
            ++n)
        {
            if (!isBlackNote(n))
                ++whiteIndex;
        }


        /*
         * 计算黑键位置
         */
        int boundaryY =
            y() +
            static_cast<int>(
                std::round(
                    h() -
                    whiteIndex *
                    whiteKeyHeight
                )
                );


        int blackY =
            boundaryY -
            blackKeyHeight / 2;


        if (blackY < y())
        {
            blackY = y();
        }


        if (blackY + blackKeyHeight >
            y() + h())
        {
            blackY =
                y() +
                h() -
                blackKeyHeight;
        }


        /*
         * 鼠标在黑键里面
         */
        if (mouseX >= x() &&
            mouseX <= x() + blackKeyWidth &&
            mouseY >= blackY &&
            mouseY <= blackY + blackKeyHeight)
        {
            return note;
        }
    }


    /*
     * ======================================================
     * 第二优先级：白键
     * ======================================================
     */
    if (mouseX < x() ||
        mouseX > x() + w() ||
        mouseY < y() ||
        mouseY > y() + h())
    {
        return -1;
    }


    /*
     * 从顶部开始计算
     *
     * 顶部：
     *
     * B7
     *
     * 底部：
     *
     * C0
     */
    int topIndex =
        static_cast<int>(
            (mouseY - y()) /
            whiteKeyHeight
            );


    if (topIndex < 0 ||
        topIndex >= WHITE_KEYS)
    {
        return -1;
    }


    /*
     * 翻转白键编号
     */
    int whiteIndex =
        WHITE_KEYS -
        1 -
        topIndex;


    /*
     * C D E F G A B
     */
    static const int whitePitch[7] =
    {
        0,
        2,
        4,
        5,
        7,
        9,
        11
    };


    int octave =
        whiteIndex / 7;


    int keyInOctave =
        whiteIndex % 7;


    int note =
        octave * 12 +
        whitePitch[keyInOctave];


    return note;
}


/*
 * ==========================================================
 * 鼠标事件
 * ==========================================================
 */
int PianoKeyboard::handle(int event)
{
    switch (event)
    {
        /*
         * ==================================================
         * 鼠标按下
         * ==================================================
         */
    case FL_PUSH:
    {
        if (!audioPreviewEnabled)
            return 0;

        /*
         * 只处理鼠标左键
         */
        if (Fl::event_button() !=
            FL_LEFT_MOUSE)
        {
            return 0;
        }


        int mouseX =
            Fl::event_x();

        int mouseY =
            Fl::event_y();


        int note =
            findNote(
                mouseX,
                mouseY
            );


        /*
         * 点击到了琴键
         */
        if (note >= 0 &&
            note < TOTAL_NOTES)
        {
            /*
             * 当前琴键变色
             */
            pressedNote = note;

            // 开始实时发声。A1 以下由 KeyboardAudio 自动静音。
            if (audio)
                audio->playNote(note, manualPreviewChannel);

            /*
             * 请求重绘
             */
            redraw();


            /*
             * 告诉 FLTK：
             *
             * 这个 Widget 正在处理鼠标操作。
             *
             * 后续 FL_DRAG / FL_RELEASE
             * 都会继续发送到这里。
             */
            return 1;
        }


        return 0;
    }


    /*
     * ==================================================
     * 鼠标拖动
     * ==================================================
     */
    case FL_DRAG:
    {
        if (!audioPreviewEnabled)
            return 0;

        /*
         * 没有按住琴键时，
         * 不处理拖动。
         */
        if (pressedNote == -1)
        {
            return 0;
        }


        int mouseX =
            Fl::event_x();

        int mouseY =
            Fl::event_y();


        int note =
            findNote(
                mouseX,
                mouseY
            );


        /*
         * =================================================
         * 鼠标拖到了另一个琴键
         * =================================================
         */
        if (note >= 0 &&
            note < TOTAL_NOTES)
        {
            /*
             * 当前琴键改变
             *
             * 例如：
             *
             * C4 → D4
             *
             * pressedNote：
             *
             * 48 → 50
             */
            if (pressedNote != note)
            {
                pressedNote = note;
                // 切换到当前琴键的音高。
                // 低于 A1 时自动停止发声，但保留按键视觉反馈。
                if (audio)
                    audio->playNote(note, manualPreviewChannel);

                redraw();
            }
        }
        else
        {
            /*
             * 鼠标拖出了 Piano Keyboard
             *
             * 没有琴键被按住
             */
            if (pressedNote != -1)
            {
                pressedNote = -1;
                if (audio)
                    audio->stopNote(manualPreviewChannel);

                redraw();
            }
        }


        return 1;
    }


    /*
     * ==================================================
     * 鼠标释放
     * ==================================================
     */
    case FL_RELEASE:
    {
        /*
         * 松开鼠标后，
         * 当前琴键恢复正常颜色。
         */
        pressedNote = -1;

        if (audio && audioPreviewEnabled)
            audio->stopNote(manualPreviewChannel);

        redraw();


        return 1;
    }


    default:
        return Fl_Widget::handle(event);
    }
}
