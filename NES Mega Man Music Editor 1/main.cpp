
#include <FL/Fl.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Scrollbar.H>
#include <FL/fl_draw.H>
#include <FL/fl_ask.H>
#include <SDL3/SDL.h>
#include <algorithm>
#include <string>
#include "AsmEditor.h"
#include "MenuBar.h"
#include "AsmParser.h"
#include "PianoKeyboard.h"
#include "KeyboardAudio.h"
#include "PianoRoll.h"
#include "Playback.h"
#include "StatusBar.h"
#include "MeasureRuler.h"

// ==================== ==================== ====================


// A true viewport-level overlay. Unlike PianoRoll (which is scrolled and clipped
// by Fl_Scroll), this narrow sibling widget stays fixed at the viewport's left edge.
class PlayheadOverlay : public Fl_Widget
{
public:
    PlayheadOverlay(int X, int Y, int H) : Fl_Widget(X, Y, 3, H)
    {
        box(FL_NO_BOX);
        hide();
    }

    void draw() override
    {
        if (!visible()) return;
        fl_color(fl_rgb_color(255, 55, 25));
        fl_line_style(FL_SOLID, 2);
        fl_line(x() + 1, y(), x() + 1, y() + h() - 1);
        fl_line_style(FL_SOLID, 0);
    }
};
// Transparent full-window target for files dragged from the file manager.
// Non-DND events are passed through to the existing child widgets.
class FileDropTarget : public Fl_Widget
{
public:
    FileDropTarget(
        int X,
        int Y,
        int W,
        int H,
        AsmEditorContext* context)
        : Fl_Widget(X, Y, W, H),
        context_(context)
    {
        box(FL_NO_BOX);
    }

    int handle(int event) override
    {
        switch (event)
        {
        case FL_DND_ENTER:
        case FL_DND_DRAG:
        case FL_DND_LEAVE:
        case FL_DND_RELEASE:
            return 1;

        case FL_PASTE:
        {
            const char* text = Fl::event_text();
            const int length = Fl::event_length();

            if (!text || length <= 0)
                return 1;

            std::string path(text, static_cast<std::size_t>(length));

            // Remove line endings commonly included in dropped file lists.
            while (!path.empty() &&
                (path.back() == '\r' || path.back() == '\n'))
            {
                path.pop_back();
            }

            // This editor currently accepts one ASM file per drop.
            // Reject multiple paths rather than treating them as one filename.
            if (path.empty() ||
                path.find('\r') != std::string::npos ||
                path.find('\n') != std::string::npos)
            {
                fl_alert("Please drop one ASM file at a time.");
                return 1;
            }

            openAsmFileFromDrop(context_, path.c_str());
            return 1;
        }

        default:
            return 0;
        }
    }
    void draw() override
    {
        // Invisible event-receiving widget.
    }
private:
    AsmEditorContext* context_;
};

namespace
{
    void retryKeyboardAudio(void* userdata)
    {
        auto* audio =
            static_cast<KeyboardAudio*>(userdata);

        if (!audio || audio->isInitialized())
            return;

        if (!audio->initialize())
        {
            // Retry later without creating another thread.
            Fl::add_timeout(
                5.0,
                retryKeyboardAudio,
                userdata
            );
        }
    }
}

class StatusBar;

class MainWindow : public Fl_Double_Window
{
public:
    MainWindow(int W, int H, const char* title)
        : Fl_Double_Window(W, H, title),
        scroll_(nullptr),
        piano_(nullptr),
        ruler_(nullptr),
        horizontalBar_(nullptr),
        roll_(nullptr),
        keyboardViewport_(nullptr)
    {
    }

    void setWidgets(
        Fl_Scroll* scroll,
        PianoKeyboard* piano,
        MeasureRuler* ruler,
        Fl_Scrollbar* horizontalBar,
        PianoRoll* roll,
        Fl_Group* keyboardViewport,
        PlayheadOverlay* playheadOverlay,
        FileDropTarget* fileDropTarget)
    {
        scroll_ = scroll;
        piano_ = piano;
        ruler_ = ruler;
        horizontalBar_ = horizontalBar;
        roll_ = roll;
        keyboardViewport_ = keyboardViewport;
        playheadOverlay_ = playheadOverlay;
        fileDropTarget_ = fileDropTarget;
        if (roll_) roll_->setViewportWidth((std::max)(1, w() - PianoKeyboard::KEYBOARD_WIDTH));

        if (ruler_)
            ruler_->setScroll(scroll_);
    }


    void setStatusBar(StatusBar* statusBar) { statusBar_ = statusBar; }

    void resize(int X, int Y, int W, int H) override
    {
        bool wasAtBottom = false;

        if (scroll_ && piano_)
        {
            const int oldMaxY =
                (std::max)(0, piano_->h() - scroll_->h());

            wasAtBottom =
                scroll_->yposition() >= oldMaxY - 1;
        }

        Fl_Double_Window::resize(X, Y, W, H);
        if (fileDropTarget_)
            fileDropTarget_->resize(0, 0, W, H);

        const int menuHeight = 24;
        const int statusHeight = 24;
        if (statusBar_) statusBar_->resize(0, H - statusHeight, W, statusHeight);

        if (ruler_)
            ruler_->resize(
                0,
                menuHeight,
                W,
                MeasureRuler::HEADER_HEIGHT
            );

        if (keyboardViewport_)
            keyboardViewport_->resize(
                0,
                menuHeight + MeasureRuler::HEADER_HEIGHT,
                PianoKeyboard::KEYBOARD_WIDTH,
                (std::max)(1, H - menuHeight - MeasureRuler::HEADER_HEIGHT - Fl::scrollbar_size() - statusHeight)
            );

        if (scroll_)
            scroll_->resize(
                PianoKeyboard::KEYBOARD_WIDTH,
                menuHeight + MeasureRuler::HEADER_HEIGHT,
                (std::max)(1, W - PianoKeyboard::KEYBOARD_WIDTH),
                (std::max)(1, H - menuHeight - MeasureRuler::HEADER_HEIGHT - Fl::scrollbar_size() - statusHeight)
            );

        if (playheadOverlay_)
            playheadOverlay_->resize(
                PianoKeyboard::KEYBOARD_WIDTH,
                menuHeight + MeasureRuler::HEADER_HEIGHT,
                3,
                (std::max)(1, H - menuHeight - MeasureRuler::HEADER_HEIGHT - Fl::scrollbar_size() - statusHeight)
            );

        if (roll_)
        {
            roll_->setViewportWidth((std::max)(1, W - PianoKeyboard::KEYBOARD_WIDTH));
            if (ruler_)
                ruler_->setContentWidth(roll_->w());
        }

        if (horizontalBar_)
        {
            horizontalBar_->resize(
                0,
                H - Fl::scrollbar_size() - statusHeight,
                (std::max)(1, W),
                Fl::scrollbar_size()
            );
            if (roll_ && scroll_)
            {
                const int contentWidth = (std::max)(1, roll_->w());
                const int viewportWidth = (std::max)(1, scroll_->w());
                const int maxScrollX = (std::max)(0, contentWidth - viewportWidth);
                // Scrollbar bounds are scroll offsets, not content dimensions.
                // Do not allow scrolling beyond the final measure into the
                // empty Fl_Scroll viewport background.
                horizontalBar_->bounds(0, maxScrollX);
                horizontalBar_->slider_size(
                    (std::min)(1.0, static_cast<double>(viewportWidth) / contentWidth));
                const int currentX = scroll_->xposition();
                const int targetX = (std::max)(0, (std::min)(currentX, maxScrollX));
                horizontalBar_->value(targetX);
                if (targetX != currentX)
                    scroll_->scroll_to(targetX, scroll_->yposition());
            }
        }

        if (scroll_ && piano_)
        {
            // Resizing changes the visible height and therefore the valid
            // vertical scroll range. Clamp the old position even when the
            // user was not at the bottom; otherwise the keyboard can be
            // shifted too far upward and leave a gray gap below C0.
            const int newMaxY =
                (std::max)(0, piano_->h() - scroll_->h());
            const int targetY = wasAtBottom
                ? newMaxY
                : (std::min)(newMaxY, (std::max)(0, scroll_->yposition()));

            if (targetY != scroll_->yposition())
                scroll_->scroll_to(scroll_->xposition(), targetY);
        }

        if (piano_ && scroll_)
            piano_->position(
                0,
                menuHeight + MeasureRuler::HEADER_HEIGHT - scroll_->yposition()
            );

        if (scroll_)
            scroll_->redraw();

        if (ruler_)
            ruler_->redraw();
    }


private:
    Fl_Scroll* scroll_;
    PianoKeyboard* piano_;
    MeasureRuler* ruler_;
    Fl_Scrollbar* horizontalBar_;
    PianoRoll* roll_;
    Fl_Group* keyboardViewport_;
    PlayheadOverlay* playheadOverlay_ = nullptr;
    FileDropTarget* fileDropTarget_ = nullptr;
    StatusBar* statusBar_ = nullptr;
};


// ==================== ==================== ====================

int main()
{
    // 必须先于 MainWindow 和 PianoKeyboard 创建，
    // 确保音频对象的生命周期覆盖整个 UI 生命周期。
    KeyboardAudio keyboardAudio;

    MainWindow window(
        800,
        600,
        "NES Mega Man Music Editor 1 1"
    );

   // 实时键盘音频初始化失败时，编辑器仍然正常启动。
   const bool keyboardAudioReady =
       keyboardAudio.initialize();

    const int menuBarHeight = 24;  // Menu bar height

    AsmPreviewWindow preview;
    // Keep document state initialized before constructing menu callbacks.
    AsmEditorContext asmContext{};
    asmContext.preview = &preview;
    asmContext.hasDocument = false;
    preview.setEditorContext(&asmContext);
    asmContext.window = &window;

    window.begin();
    PlaybackController playback;
    asmContext.playback = &playback;

    StatusBar statusBar(0, window.h() - 24, window.w(), 24);
    statusBar.setChannelToggleCallback(
        [](int channel, bool enabled, void* userdata)
        {
            auto* audio = static_cast<KeyboardAudio*>(userdata);

            if (audio)
                audio->setChannelEnabled(channel, enabled);
        },
        &keyboardAudio
    );
    asmContext.statusBar = &statusBar;
    window.setStatusBar(&statusBar);
    MenuBarController menuBarController(
        0,
        0,
        window.w(),
        menuBarHeight,
        asmContext,
        playback,
        keyboardAudio
    );

    // Both the title-bar close button and File > Exit use the same unsaved check.
    window.callback(
        [](Fl_Widget* widget, void* data) {
        closeApplication(
            static_cast<AsmEditorContext*>(data)
        );
        },
        &asmContext
    );

    // ASM parsing and preview are kept enabled.
    MeasureRuler measureHeader(
        0,
        menuBarHeight,
        window.w(),
        MeasureRuler::HEADER_HEIGHT
    );

    // ASM parsing and preview are kept enabled.
    // Scroll viewport begins to the right of the fixed keyboard.
    // This prevents FLTK's scroll clipping/redraw from painting over it.
    Fl_Scroll scroll(
        PianoKeyboard::KEYBOARD_WIDTH,
        menuBarHeight + MeasureRuler::HEADER_HEIGHT,
        window.w() - PianoKeyboard::KEYBOARD_WIDTH,
        window.h() - menuBarHeight - MeasureRuler::HEADER_HEIGHT - Fl::scrollbar_size() - 24
    );

    // The horizontal scrollbar is a separate full-width widget at the
    // bottom of the window. Keep only the scroll area's vertical bar.
    scroll.type(Fl_Scroll::VERTICAL);
    scroll.hscrollbar.hide();

    // Only the piano roll is inside Fl_Scroll; the keyboard is fixed outside it.
    scroll.begin();
    PianoRoll roll(
        PianoKeyboard::KEYBOARD_WIDTH,
        menuBarHeight + MeasureRuler::HEADER_HEIGHT,
        (std::max)(1, window.w() - PianoKeyboard::KEYBOARD_WIDTH),
        PianoRoll::NUM_KEYS * PianoRoll::KEY_HEIGHT
    );
    scroll.end();

    // Clip the vertically moving keyboard to its own viewport. Without this,
    // scrolling can move the keyboard over the menu bar and steal its mouse events.
    Fl_Group keyboardViewport(
        0,
        menuBarHeight + MeasureRuler::HEADER_HEIGHT,
        PianoKeyboard::KEYBOARD_WIDTH,
        window.h() - menuBarHeight - MeasureRuler::HEADER_HEIGHT - Fl::scrollbar_size() - 24
    );
    keyboardViewport.clip_children(1);
    keyboardViewport.begin();
    PianoKeyboard piano(
        0,
        menuBarHeight + MeasureRuler::HEADER_HEIGHT,
        PianoKeyboard::KEYBOARD_WIDTH,
        PianoKeyboard::KEYBOARD_HEIGHT,
        &keyboardAudio
    );
    keyboardViewport.end();
    // Full-width horizontal scrollbar, including the keyboard's left column.
    Fl_Scrollbar horizontalBar(
        0,
        window.h() - Fl::scrollbar_size() - 24,
        window.w(),
        Fl::scrollbar_size()
    );
    horizontalBar.type(FL_HORIZONTAL);
    horizontalBar.value(scroll.xposition());
    horizontalBar.bounds(0, (std::max)(0, roll.w() - scroll.w()));
    horizontalBar.slider_size(
        static_cast<double>((std::max)(1, scroll.w())) /
        static_cast<double>((std::max)(1, roll.w()))
    );

    FileDropTarget fileDropTarget(
        0,
        0,
        window.w(),
        window.h(),
        &asmContext
    );

    // Create the playhead overlay after it, so the overlay is topmost.
    PlayheadOverlay playheadOverlay(
        PianoKeyboard::KEYBOARD_WIDTH,
        menuBarHeight + MeasureRuler::HEADER_HEIGHT,
        window.h() - menuBarHeight - MeasureRuler::HEADER_HEIGHT - Fl::scrollbar_size() - 24
    );

    window.end();

    asmContext.roll = &roll;
    asmContext.piano = &piano;
    asmContext.horizontalBar = &horizontalBar;
    asmContext.scroll = &scroll;
    asmContext.window = &window;
    asmContext.ruler = &measureHeader;
    measureHeader.setContentWidth(roll.w());
    window.setWidgets(
        &scroll,
        &piano,
        &measureHeader,
        &horizontalBar,
        &roll,
        &keyboardViewport,
        &playheadOverlay,
        &fileDropTarget
    );
    playback.attach(&roll, &piano, &scroll, &horizontalBar, &measureHeader, &playheadOverlay);
    playback.setStatusBar(&statusBar);

    RulerSync sync = {
        &scroll, &measureHeader, &piano,
        menuBarHeight + MeasureRuler::HEADER_HEIGHT
    };
    horizontalBar.callback(horizontalScrollCallback, &sync);
    scroll.scrollbar.callback(verticalScrollCallback, &sync);

    window.resizable(&scroll);
    window.show();

    // Retry audio initialization if no playback device was available
    // during application startup.
    if (!keyboardAudioReady)
    {
        Fl::add_timeout(
            5.0,
            retryKeyboardAudio,
            &keyboardAudio
        );
    }
    const int result = Fl::run();

    // Ensure no retry callback can outlive KeyboardAudio.
    Fl::remove_timeout(
        retryKeyboardAudio,
        &keyboardAudio
    );
    // 保留原有 Playback 清理顺序。
    playback.detach();
    asmContext.playback = nullptr;

    keyboardAudio.shutdown();

    return result;
}
