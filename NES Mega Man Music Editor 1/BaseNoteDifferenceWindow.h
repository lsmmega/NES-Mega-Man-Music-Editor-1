#pragma once

#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Output.H>
#include <FL/Fl_Button.H>

class BaseNoteDifferenceWindow : public Fl_Double_Window
{
public:
    BaseNoteDifferenceWindow();

private:
    static void calculateCallback(Fl_Widget*, void* data);
    void calculate();

    Fl_Choice baseNoteChoice_;
    Fl_Choice noteChoice_;
    Fl_Output differenceOutput_;
    Fl_Output statusOutput_;
    Fl_Button calculateButton_;
};