#include "ChannelMenu.h"

#include <FL/Fl.H>
#include <FL/Fl_Menu_.H>
#include "PianoRoll.h"
#include "PianoKeyboard.h"
namespace
{
const char* const kChannelMenuPaths[] = {
    "Edit/Channel/Pulse 1",
    "Edit/Channel/Pulse 2",
    "Edit/Channel/Triangle",
    "Edit/Channel/Noise"
};
constexpr int kChannelCount = 4;
}

ChannelMenu::ChannelMenu(AsmEditorContext& context)
    : context_(&context)
{
    for (int i = 0; i < kChannelCount; ++i)
    {
        itemData_[i].context = &context;
        itemData_[i].channelIndex = i;
    }
}

void ChannelMenu::addItems(Fl_Menu_Bar& menuBar)
{
    for (int i = 0; i < kChannelCount; ++i)
    {
        menuBar.add(kChannelMenuPaths[i], 0, visibilityCallback,
                    &itemData_[i], FL_MENU_RADIO);
    }
}

void ChannelMenu::visibilityCallback(Fl_Widget*, void* data)
{
    ItemData* itemData = static_cast<ItemData*>(data);
    if (!itemData || !itemData->context)
        return;

    AsmEditorContext* context = itemData->context;
    const int selected = itemData->channelIndex;
    if (selected < 0 || selected >= kChannelCount ||
        !context->channelAvailable[selected])
        return;

    // Clicking the active item clears the selection; otherwise select one channel.
    context->selectedChannel =
        (context->selectedChannel == selected) ? -1 : selected;

    if (context->menuBar)
    {
        for (int i = 0; i < kChannelCount; ++i)
        {
            const int menuIndex = context->menuBar->find_index(kChannelMenuPaths[i]);
            if (menuIndex < 0)
                continue;

            int flags = FL_MENU_RADIO;
            if (context->selectedChannel == i)
                flags |= FL_MENU_VALUE;
            if (!context->channelAvailable[i])
                flags |= FL_MENU_INACTIVE;
            context->menuBar->mode(menuIndex, flags);
        }
        context->menuBar->redraw();
    }

    if (context->roll)
    {
        context->roll->setSelectedChannel(
            context->selectedChannel < 0 ? -1 : context->selectedChannel + 1);
    }

    if (context->piano)
    {
        // 未选择声道时保持原来的 Pulse 1 手动试听行为。
        context->piano->setManualPreviewChannel(
            context->selectedChannel < 0
                ? 1
                : context->selectedChannel + 1
        );
    }
}
