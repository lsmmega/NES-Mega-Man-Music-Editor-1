#pragma once
#include <FL/Fl_Double_Window.H>
class AboutDialog : public Fl_Double_Window
{
public:
    AboutDialog();
private:
    static void closeCallback(Fl_Widget*, void*);
};
