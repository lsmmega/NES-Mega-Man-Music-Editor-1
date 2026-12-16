#pragma once

#include <FL/Fl_Menu_Bar.H>
#include "AsmEditor.h"

// Owns the Edit > Channel menu callbacks and their persistent callback data.
class ChannelMenu
{
public:
    explicit ChannelMenu(AsmEditorContext& context);

    // Adds the four channel entries to the supplied menu bar.
    void addItems(Fl_Menu_Bar& menuBar);

private:
    struct ItemData
    {
        AsmEditorContext* context;
        int channelIndex;
    };

    static void visibilityCallback(Fl_Widget* widget, void* data);

    AsmEditorContext* context_;
    ItemData itemData_[4];
};
