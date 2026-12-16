#pragma once
#ifndef REGISTER_WINDOW_H
#define REGISTER_WINDOW_H

#include <FL/Fl_Double_Window.H>

class Fl_Box;
class KeyboardAudio;
class RegisterWindow : public Fl_Double_Window
{
public:
    explicit RegisterWindow(KeyboardAudio& audio);
    ~RegisterWindow() override;

private:
    static void timerCallback(void* data);
    void updateRegisters();

    KeyboardAudio* audio_;
    Fl_Box* display_;
};

#endif
