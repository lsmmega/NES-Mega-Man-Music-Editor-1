#pragma once

#include <FL/Fl_Menu_Bar.H>

#include "AsmEditor.h"
#include "ChannelMenu.h"

class PlaybackController;
class BaseNoteDifferenceWindow;
class KeyboardAudio;
class RegisterWindow;
class AboutDialog;

// Shared application exit handler.
void closeApplication(AsmEditorContext* context);
// Owns the application's menu bar and the callback data used by its menus.
// Construct this while the parent FLTK window is in begin() mode.
class MenuBarController
{
public:
    MenuBarController(int x, int y, int w, int h,
        AsmEditorContext& context,
        PlaybackController& playback,
        KeyboardAudio& audio);

    ~MenuBarController();

    Fl_Menu_Bar& widget() { return menuBar_; }
    const Fl_Menu_Bar& widget() const { return menuBar_; }

private:
    static void exitCallback(Fl_Widget* widget, void* data);
    static void aboutCallback(Fl_Widget* widget, void* data);

    static void baseNoteDifferenceCallback(
        Fl_Widget* widget,
        void* data
    );

    // 注意：必须与 MenuBar.cpp 中的名称完全一致。
    static void registersCallback(
        Fl_Widget* widget,
        void* data
    );

    AsmEditorContext* context_;
    Fl_Menu_Bar menuBar_;
    ChannelMenu channelMenu_;

    BaseNoteDifferenceWindow* differenceWindow_ = nullptr;
    RegisterWindow* registerWindow_ = nullptr;
    AboutDialog* aboutDialog_ = nullptr;
    PlaybackController* playback_ = nullptr;
    KeyboardAudio* audio_ = nullptr;
};