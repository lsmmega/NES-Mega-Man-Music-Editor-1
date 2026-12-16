#include "MusicTemplate.h"
#include "AsmEditorInternal.h"
#include "AsmLabelUtils.h"
#include "StatusBar.h"

#include "AsmEditor.h"
#include "PianoRoll.h"
#include "MeasureRuler.h"

#include <FL/Fl_Input.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Window.H>
#include <FL/fl_ask.H>

#include <algorithm>
#include <cctype>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

struct MusicOptionDialog
{
    AsmEditorContext* context;
    Fl_Window* window;
    Fl_Input* title;
    Fl_Input* names[5];
    Fl_Check_Button* enabled[4];
};

static std::string safeAsmSymbol(std::string s)
{
    for (char& c : s)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') c = '_';
    if (s.empty()) s = "music";
    // Standard labels cannot begin with a decimal digit.
    if (std::isdigit(static_cast<unsigned char>(s.front())))
        s.insert(s.begin(), '_');
    return s;
}

// Dollar signs and '@' characters are forbidden in names.
static bool containsIllegalCharacter(const char* value)
{
    if (!value)
        return false;

    const std::string name(value);
    return name.find('$') != std::string::npos ||
        name.find('@') != std::string::npos;
}

// A name cannot consist solely of a decimal number in the 16-bit range 0..65535.
static bool isForbidden16BitDecimal(const char* value)
{
    if (!value || !*value) return false;
    unsigned int number = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(value); *p; ++p)
    {
        if (!std::isdigit(*p)) return false;
        number = number * 10u + static_cast<unsigned int>(*p - '0');
        if (number > 65535u) return false;
    }
    return number <= 65535u;
}

// Validate the title extracted from an ASM music label.
// Example: music_bombman: -> title "music_bombman".
    bool isValidMusicTitleFromAsm(const std::string& content)
    {
        static const std::regex musicLabelPattern(
            R"(^\s*(music_[^:\s]+)\s*:\s*$)",
            std::regex_constants::icase);

        static const std::regex numericLabelPattern(
            R"(^\s*(\d+)\s*:\s*$)");

        std::istringstream input(content);
        std::string line;
        std::smatch match;

        while (std::getline(input, line))
        {
            // Reject numeric labels from 0: through 65535:.
            if (std::regex_match(line, match, numericLabelPattern))
            {
                const std::string title = match[1].str();
                if (isForbidden16BitDecimal(title.c_str()))
                    return false;

                continue;
            }

            // Validate the name in music_<name>:.
            if (std::regex_match(line, match, musicLabelPattern))
            {
                const std::string title = match[1].str().substr(6);

                if (containsIllegalCharacter(title.c_str()) ||
                    isForbidden16BitDecimal(title.c_str()))
                {
                    return false;
                }
            }
        }

        return true;
    }

static bool rejectForbidden16BitDecimal(const char* value, const char* fieldName)
{
    if (!isForbidden16BitDecimal(value)) return false;
    fl_alert("Illegal characters: %s cannot be a decimal number from 0 to 65535.", fieldName);
    return true;
}

static void createMusicOptionCallback(Fl_Widget*, void* data)
{
    MusicOptionDialog* d = static_cast<MusicOptionDialog*>(data);
    if (!d || !d->context) return;
    if (!d->title->value()[0]) { fl_alert("Please enter a title."); return; }
    if (containsIllegalCharacter(d->title->value()))
    { fl_alert("Illegal characters: the \"$\" character is not allowed in the title."); return; }
    if (rejectForbidden16BitDecimal(d->title->value(), "Title")) return;
    for (int i = 0; i < 4; ++i)
    {
        // Disabled channels are emitted as .WORD 0, so their name fields are ignored.
        if (!d->enabled[i]->value()) continue;
        if (!d->names[i]->value()[0])
        { fl_alert("Please enter a name for each enabled channel."); return; }
        if (containsIllegalCharacter(d->names[i]->value()))
        { fl_alert("Illegal characters: the \"$\" character is not allowed in enabled channel names."); return; }
        if (rejectForbidden16BitDecimal(d->names[i]->value(), "Enabled channel name")) return;
    }
    if (!d->names[4]->value()[0]) { fl_alert("Please enter a modulator name."); return; }
    if (containsIllegalCharacter(d->names[4]->value()))
    { fl_alert("Illegal characters: the \"$\" character is not allowed in the modulator name."); return; }
    if (rejectForbidden16BitDecimal(d->names[4]->value(), "Modulator name")) return;

    // Names entered in Music Option are used as the standard labels.
    // Do not prepend the title to channel labels.
    // Labels beginning with a decimal digit are prefixed with an underscore
    // to satisfy the ASM label naming rules.
    std::string song = safeAsmSymbol(d->title->value());
    std::string channelLabels[5];
    for (int i = 0; i < 5; ++i)
        channelLabels[i] = safeAsmSymbol(d->names[i]->value());
    // Check the actual labels that will be emitted.
    // Label names are compared case-sensitively.
    std::vector<std::string> emittedLabels;
    emittedLabels.push_back(song);
    for (int i = 0; i < 4; ++i)
    {
        if (d->enabled[i]->value())
            emittedLabels.push_back(channelLabels[i]);
    }
    emittedLabels.push_back(channelLabels[4]);

    std::vector<std::string> labelKeys;
    for (const auto& label : emittedLabels)
    {
        const std::string key = asmLabelKey(label);
        if (std::find(labelKeys.begin(), labelKeys.end(), key) != labelKeys.end())
        {
            fl_alert("Two or more generated ASM labels have the same name (ignoring case). Please choose unique names.");
            return;
        }
        labelKeys.push_back(key);
    }

    std::string content = song + ":\n\tmusic_header\n";
    for (int i = 0; i < 5; ++i)
    {
        content += "\t.WORD ";
        if (i < 4 && !d->enabled[i]->value()) content += "0";
        else content += channelLabels[i];
        content += "\n";
    }
    content += "\n";
    for (int i = 0; i < 4; ++i)
    {
        if (!d->enabled[i]->value()) continue;
        content += channelLabels[i] + ":\n\tmusic_end\n";
    }
    content += channelLabels[4] + ":\n\tmodulator_set 0, 0, 0, volume_decay, 0, 0\n";
    // Validate and parse the complete generated ASM before changing
    // the current document or editor state.
    std::vector<PianoRollNote> parsedNotes;
    std::string preparationError;
    std::vector<std::string> validationWarnings;

    if (!AsmEditorInternal::prepareAsmForPianoRoll(
        content,
        parsedNotes,
        preparationError,
        validationWarnings))
    {
        fl_alert("%s", preparationError.c_str());
        return;
    }
    d->context->currentPath.clear();
    if (d->context->statusBar) {
        d->context->statusBar->setFilename("");
        d->context->statusBar->setTimestamp(0.0);
        d->context->statusBar->setTempo(0);
    }
    d->context->hasDocument = true;
    updateDocumentMenuState(d->context);
    d->context->preview->setFileAsUnsaved("", content);
    updateChannelMenuAvailability(d->context, content);
    d->context->preview->show();
    d->context->preview->redraw();
    // Refresh the piano roll and all dependent scroll/ruler geometry for the
    // newly generated untitled document. Clearing notes alone leaves stale
    // dimensions and offsets from the previously opened file.
    refreshPianoRollFromNotes(d->context, parsedNotes);
    if (d->context->scroll)
    {
        d->context->scroll->scroll_to(0, 0);
        d->context->scroll->init_sizes();
        d->context->scroll->redraw();
    }
    if (d->context->ruler && d->context->roll)
        d->context->ruler->redraw();
    d->window->hide();
    delete d->window;
    delete d;
}

static void cancelMusicOptionCallback(Fl_Widget*, void* data)
{
    MusicOptionDialog* d = static_cast<MusicOptionDialog*>(data);
    if (d) { d->window->hide(); delete d->window; delete d; }
}

static void channelEnableCallback(Fl_Widget* widget, void* data)
{
    MusicOptionDialog* d = static_cast<MusicOptionDialog*>(data);
    if (!d || !widget) return;
    for (int i = 0; i < 4; ++i)
    {
        if (widget == d->enabled[i])
        {
            if (d->enabled[i]->value()) d->names[i]->activate();
            else d->names[i]->deactivate();
            d->names[i]->redraw();
            return;
        }
    }
}

void showMusicOptionDialog(AsmEditorContext* context)
{
    MusicOptionDialog* d = new MusicOptionDialog{};
    d->context = context;
    d->window = new Fl_Window(420, 360, "Music Options");
    d->window->begin();
    d->title = new Fl_Input(145, 15, 250, 25, "Title:");
    const char* labels[] = { "Pulse 1:", "Pulse 2:", "Triangle:", "Noise:", "Modulator:" };
    for (int i = 0; i < 5; ++i)
    {
        int y = 55 + i * 42;
        d->names[i] = new Fl_Input(145, y, 250, 25, labels[i]);
        if (i < 4)
        {
            d->enabled[i] = new Fl_Check_Button(15, y, 115, 25, "Enable");
            d->enabled[i]->value(1);
            d->enabled[i]->callback(channelEnableCallback, d);
            d->names[i]->activate();
        }
    }
    Fl_Button* create = new Fl_Button(205, 300, 90, 30, "Create");
    Fl_Button* cancel = new Fl_Button(305, 300, 90, 30, "Cancel");
    create->callback(createMusicOptionCallback, d);
    cancel->callback(cancelMusicOptionCallback, d);
    d->window->end();
    d->window->set_modal();
    d->window->show();
}

