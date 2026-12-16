#include "RegisterWindow.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <cstdint>
#include <cstdio>
#include <string>

#include "KeyboardAudio.h"
namespace
{
    constexpr int REGISTER_COUNT = 22;
    constexpr double REGISTER_REFRESH_INTERVAL = 1.0 / 60.0;

    constexpr unsigned int REGISTER_ADDRESSES[REGISTER_COUNT] =
    {
        0x4000, 0x4001, 0x4002, 0x4003,
        0x4004, 0x4005, 0x4006, 0x4007,
        0x4008, 0x4009, 0x400A, 0x400B,
        0x400C, 0x400D, 0x400E, 0x400F,
        0x4010, 0x4011, 0x4012, 0x4013,
        0x4015, 0x4017
    };
}

RegisterWindow::RegisterWindow(KeyboardAudio& audio)
    : Fl_Double_Window(300, 600, "APU Registers"),
      audio_(&audio),
      display_(nullptr)
{
    begin();

    display_ = new Fl_Box(10, 10, 280, 580);
    display_->box(FL_DOWN_BOX);
    display_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    display_->labelfont(FL_COURIER);
    display_->labelsize(14);
    end();

    size_range(300, 600, 300, 600);
    fullscreen_off();

    updateRegisters();

    Fl::add_timeout(REGISTER_REFRESH_INTERVAL, timerCallback, this);
}

RegisterWindow::~RegisterWindow()
{
    Fl::remove_timeout(timerCallback, this);
}

void RegisterWindow::timerCallback(void* data)
{
    auto* window = static_cast<RegisterWindow*>(data);
    if (!window)
        return;

    if (window->visible())
        window->updateRegisters();
    Fl::repeat_timeout(REGISTER_REFRESH_INTERVAL, timerCallback, window);
}

void RegisterWindow::updateRegisters()
{
    if (!audio_ || !display_)
        return;

    std::uint8_t values[REGISTER_COUNT]{};

    if (!audio_->getRegisterSnapshot(values))
        return;

    std::string text;
    char line[64];

    for (int i = 0; i < REGISTER_COUNT; ++i)
    {
        std::snprintf(
            line,
            sizeof(line),
            "$%04X : $%02X\n",
            REGISTER_ADDRESSES[i],
            static_cast<unsigned int>(values[i])
        );

        text += line;
    }

    display_->copy_label(text.c_str());
    display_->redraw();
}
