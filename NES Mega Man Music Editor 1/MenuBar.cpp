#include "MenuBar.h"

#include <FL/Fl.H>
#include <FL/fl_ask.H>
#include "Playback.h"
#include "BaseNoteDifferenceWindow.h"
#include "KeyboardAudio.h"
#include "RegisterWindow.h"
#include "AboutDialog.h"

void closeApplication(AsmEditorContext* context)
{
    // Check unsaved document.
    if (!confirmExitIfUnsaved(context))
        return;

    // Close Preview Window.
    if (context && context->preview)
        context->preview->hide();

    // Close Base Note Difference Window.
    if (context && context->differenceWindow)
        context->differenceWindow->hide();
    // Close Registers Window.
    if (context && context->registerWindow)
        context->registerWindow->hide();

    if (context && context->aboutDialog)
        context->aboutDialog->hide();

    // Close Main Window.
    if (context && context->window)
        context->window->hide();
}
MenuBarController::MenuBarController(int x, int y, int w, int h,
                                     AsmEditorContext& context,
                                     PlaybackController& playback,
                                     KeyboardAudio& audio)
    : context_(&context),
      menuBar_(x, y, w, h),
      channelMenu_(context),
      playback_(&playback),
      audio_(&audio)
{
    menuBar_.add("File/New", FL_CTRL + 'n', newAsmCallback, &context);
    menuBar_.add("File/Open", FL_CTRL + 'o', openAsmCallback, &context);
    menuBar_.add("File/Close", 0, closeAsmCallback, &context);
    menuBar_.add("File/Save", FL_CTRL + 's', saveAsmCallback, &context);
    menuBar_.add("File/Save As...", FL_CTRL + FL_SHIFT + 's', saveAsmAsCallback, &context);
    menuBar_.add("File/Exit", 0, exitCallback, &context);

    menuBar_.add("Play/Play", FL_F + 6, playbackPlayCallback, &playback);
    menuBar_.add("Play/Pause", 0, playbackPauseCallback, &playback);
    menuBar_.add("Play/Stop", FL_F + 7, playbackStopCallback, &playback);

    menuBar_.add(
        "Edit/Base Note Difference",
        0,
        baseNoteDifferenceCallback,
        this
    );

    menuBar_.add(
        "Edit/Text Editor",
        0,
        openAsmTextEditorCallback,
        &context
    );

    menuBar_.add(
        "Show/Registers",
        0,
        registersCallback,
        this
    );

    menuBar_.add("Help/About...", 0, aboutCallback, this);

    channelMenu_.addItems(menuBar_);

    context.menuBar = &menuBar_;
    playback.setMenuBar(&menuBar_);
    updateDocumentMenuState(&context);
    // No document is open at startup, so channel entries begin disabled.
    updateChannelMenuAvailability(&context, std::string());
}

void MenuBarController::exitCallback(Fl_Widget*, void* data)
{
    closeApplication(
        static_cast<AsmEditorContext*>(data)
    );
}

MenuBarController::~MenuBarController()
{
    if (context_ && context_->registerWindow == registerWindow_)
        context_->registerWindow = nullptr;

    delete registerWindow_;
    registerWindow_ = nullptr;

    if (context_ && context_->aboutDialog == aboutDialog_)
        context_->aboutDialog = nullptr;
    delete aboutDialog_;
    aboutDialog_ = nullptr;

    delete differenceWindow_;
    differenceWindow_ = nullptr;
}

void MenuBarController::aboutCallback(Fl_Widget*, void* data)
{
    auto* controller = static_cast<MenuBarController*>(data);
    if (!controller) return;
    if (!controller->aboutDialog_) controller->aboutDialog_ = new AboutDialog();
    if (controller->context_) controller->context_->aboutDialog = controller->aboutDialog_;
    controller->aboutDialog_->show();
}

void MenuBarController::registersCallback(
    Fl_Widget*,
    void* data)
{
    auto* controller =
        static_cast<MenuBarController*>(data);

    if (!controller || !controller->audio_)
        return;

    if (!controller->registerWindow_)
    {
        controller->registerWindow_ =
            new RegisterWindow(
                *controller->audio_
            );
    }

    if (controller->context_)
    {
        controller->context_->registerWindow =
            controller->registerWindow_;
    }

    controller->registerWindow_->show();
}
void MenuBarController::baseNoteDifferenceCallback(
    Fl_Widget*,
    void* data)
{
    auto* controller =
        static_cast<MenuBarController*>(data);

    if (!controller)
        return;

    if (!controller->differenceWindow_)
    {
        controller->differenceWindow_ =
            new BaseNoteDifferenceWindow();
    }

    // Always synchronize the Context pointer.
    if (controller->context_)
    {
        controller->context_->differenceWindow =
            controller->differenceWindow_;
    }

    controller->differenceWindow_->show();
}
