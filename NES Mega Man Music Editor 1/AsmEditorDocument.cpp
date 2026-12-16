#include "AsmEditor.h"
#include "AsmEditorInternal.h"
#include "MusicTemplate.h"
#include "StatusBar.h"
#include "AsmParser.h"
#include "PianoKeyboard.h"
#include "PianoRoll.h"
#include "MeasureRuler.h"
#include "Playback.h"
#include "AsmParserInternal.h"
#include <FL/Fl.H>
#include <FL/Fl_Native_File_Chooser.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Scrollbar.H>
#include <FL/fl_ask.H>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <regex>
#include <string>
#include <vector>

using AsmEditorInternal::calculateMediaDuration;
using AsmEditorInternal::isValidWordLabelFromAsm;
using AsmEditorInternal::updateStatusFilename;
using AsmEditorInternal::prepareAsmForPianoRoll;
using AsmEditorInternal::validateMusicDirectives;

static bool getCurrentAsmContent(AsmEditorContext* context, std::string& content);
static bool writeAsmFile(AsmEditorContext* context, const std::string& path, const std::string& content);

static std::string ensureAsmExtension(std::string path)
{
    const std::size_t slash = path.find_last_of("\\/");
    const std::size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash) ||
        path.substr(dot) != ".asm" && path.substr(dot) != ".ASM")
        path += ".asm";
    return path;
}
static bool isAsmFilePath(const std::string& path)
{
    const std::size_t slash = path.find_last_of("\\/");
    const std::size_t dot = path.find_last_of('.');

    if (dot == std::string::npos ||
        (slash != std::string::npos && dot < slash))
        return false;

    std::string extension = path.substr(dot);

    std::transform(
        extension.begin(),
        extension.end(),
        extension.begin(),
        [](unsigned char c)
        {
            return static_cast<char>(std::tolower(c));
        }
    );

    return extension == ".asm";
}
static bool confirmOpenAsmReplacement(AsmEditorContext* context)
{
    if (!context)
        return false;

    if (!context->preview ||
        !context->preview->hasUnsavedChanges())
        return true;

    const int choice = fl_choice(
        "The current ASM file has unsaved changes.\n\nSave before opening another file?",
        "Cancel", "Save", "Don't Save");

    if (choice == 0)
        return false;

    if (choice == 1)
    {
        std::string currentContent;

        if (!getCurrentAsmContent(context, currentContent))
            return false;

        if (context->currentPath.empty() ||
            !writeAsmFile(
                context,
                context->currentPath,
                currentContent))
            return false;
    }

    return true;
}

static std::vector<std::string> findMissingPulseDutyCycles(
    const std::string& content)
{
    const std::string normalizedContent =
        normalizeChannelLabels(content);

    static const std::regex channelLabelPattern(
        R"(^\s*(?:[A-Za-z_][A-Za-z0-9_]*_)?(pulse_[12]|noise)\s*:)",
        std::regex_constants::icase);

    static const std::regex musicEndPattern(
        R"(^\s*music_end\b)",
        std::regex_constants::icase);

    static const std::regex dutyCyclePattern(
        R"(^\s*duty_cycle\b)",
        std::regex_constants::icase);

    static const std::regex noiseDutyCyclePattern(
        R"(^\s*noise_duty_cycle\b)",
        std::regex_constants::icase);

    static const std::regex notePattern(
        R"(^\s*note\b)",
        std::regex_constants::icase);

    static const std::regex noiseNotePattern(
        R"(^\s*noise_note\b)",
        std::regex_constants::icase);

    // 0 = Pulse 1, 1 = Pulse 2, 2 = Noise.
    std::array<bool, 3> dutyCycleSeen = {
        false, false, false
    };

    std::array<bool, 3> firstNoteChecked = {
        false, false, false
    };

    std::istringstream input(normalizedContent);
    std::string line;

    int activeChannel = -1;

    while (std::getline(input, line))
    {
        const auto commentPos = line.find(';');
        if (commentPos != std::string::npos)
            line.erase(commentPos);

        std::smatch match;

        if (std::regex_search(line, match, channelLabelPattern))
        {
            std::string channelName = match[1].str();

            std::transform(
                channelName.begin(),
                channelName.end(),
                channelName.begin(),
                [](unsigned char c)
                {
                    return static_cast<char>(std::tolower(c));
                });

            if (channelName == "pulse_1")
                activeChannel = 0;
            else if (channelName == "pulse_2")
                activeChannel = 1;
            else
                activeChannel = 2;

            // Match parser behavior: do not process the label line itself.
            continue;
        }

        if (activeChannel < 0)
            continue;

        const std::size_t channelIndex =
            static_cast<std::size_t>(activeChannel);

        if (firstNoteChecked[channelIndex])
            continue;

        if (std::regex_search(line, musicEndPattern))
        {
            activeChannel = -1;
            continue;
        }

        if (activeChannel == 2)
        {
            if (std::regex_search(line, noiseDutyCyclePattern))
                dutyCycleSeen[channelIndex] = true;
        }
        else
        {
            if (std::regex_search(line, dutyCyclePattern))
                dutyCycleSeen[channelIndex] = true;
        }

        if (activeChannel == 2)
        {
            if (std::regex_search(line, noiseNotePattern))
                firstNoteChecked[channelIndex] = true;
        }
        else
        {
            if (std::regex_search(line, notePattern))
                firstNoteChecked[channelIndex] = true;
        }
    }

    std::vector<std::string> missingChannels;

    if (firstNoteChecked[0] && !dutyCycleSeen[0])
        missingChannels.push_back("Pulse 1");

    if (firstNoteChecked[1] && !dutyCycleSeen[1])
        missingChannels.push_back("Pulse 2");

    if (firstNoteChecked[2] && !dutyCycleSeen[2])
        missingChannels.push_back("Noise");

    return missingChannels;
}

static std::vector<std::string> findMissingVolumeChannels(
    const std::string& content)
{
    const std::string normalizedContent =
        normalizeChannelLabels(content);

    static const std::regex channelLabelPattern(
        R"(^\s*(?:[A-Za-z_][A-Za-z0-9_]*_)?(pulse_[12]|noise)\s*:)",
        std::regex_constants::icase);

    static const std::regex musicEndPattern(
        R"(^\s*music_end\b)",
        std::regex_constants::icase);

    static const std::regex volumePattern(
        R"(^\s*volume\b)",
        std::regex_constants::icase);

    static const std::regex notePattern(
        R"(^\s*note\b)",
        std::regex_constants::icase);

    static const std::regex noiseNotePattern(
        R"(^\s*noise_note\b)",
        std::regex_constants::icase);

    // 0 = Pulse 1, 1 = Pulse 2, 2 = Noise.
    std::array<bool, 3> volumeSeen = {
        false, false, false
    };

    std::array<bool, 3> firstNoteChecked = {
        false, false, false
    };

    std::istringstream input(normalizedContent);
    std::string line;

    int activeChannel = -1;

    while (std::getline(input, line))
    {
        const auto commentPos = line.find(';');
        if (commentPos != std::string::npos)
            line.erase(commentPos);

        std::smatch match;

        if (std::regex_search(line, match, channelLabelPattern))
        {
            std::string channelName = match[1].str();

            std::transform(
                channelName.begin(),
                channelName.end(),
                channelName.begin(),
                [](unsigned char c)
                {
                    return static_cast<char>(std::tolower(c));
                });

            if (channelName == "pulse_1")
                activeChannel = 0;
            else if (channelName == "pulse_2")
                activeChannel = 1;
            else
                activeChannel = 2;

            // Match parser behavior: do not process the label line itself.
            continue;
        }

        if (activeChannel < 0)
            continue;

        const std::size_t channelIndex =
            static_cast<std::size_t>(activeChannel);

        if (firstNoteChecked[channelIndex])
            continue;

        if (std::regex_search(line, musicEndPattern))
        {
            activeChannel = -1;
            continue;
        }

        if (std::regex_search(line, volumePattern))
            volumeSeen[channelIndex] = true;

        if (activeChannel == 2)
        {
            if (std::regex_search(line, noiseNotePattern))
                firstNoteChecked[channelIndex] = true;
        }
        else
        {
            if (std::regex_search(line, notePattern))
                firstNoteChecked[channelIndex] = true;
        }
    }

    std::vector<std::string> missingChannels;

    if (firstNoteChecked[0] && !volumeSeen[0])
        missingChannels.push_back("Pulse 1");

    if (firstNoteChecked[1] && !volumeSeen[1])
        missingChannels.push_back("Pulse 2");

    if (firstNoteChecked[2] && !volumeSeen[2])
        missingChannels.push_back("Noise");

    return missingChannels;
}

static bool loadAsmFile(
    AsmEditorContext* context,
    const std::string& path)
{
    if (!context || path.empty())
        return false;

    std::string content;
    std::string error;

    if (!readAsmFile(path.c_str(), content, error))
    {
        fl_alert(
            "Failed to open file:\n%s\n\nError: %s",
            path.c_str(),
            error.c_str()
        );
        return false;
    }

    if (!isValidMusicTitleFromAsm(content))
    {
        fl_alert(
            "The ASM music title or .WORD standard label "
            "contains an illegal character or forbidden name.");
        return false;
    }

    std::vector<PianoRollNote> parsedNotes;
    std::string preparationError;
    std::vector<std::string> validationWarnings;

    // Validate and parse before changing the current document.
    if (!prepareAsmForPianoRoll(
        content,
        parsedNotes,
        preparationError,
        validationWarnings))
    {
        fl_alert("%s", preparationError.c_str());
        return false;
    }
    // The new document has passed complete ASM validation.
    // Set this before setNotes() triggers the document-updated callback.
    if (context->playback)
        context->playback->setAsmChannelEndMarkersValidated(true);

    // Stop the previous song and reset playback time before loading
    // the newly selected ASM file.
    if (context->playback)
        context->playback->stop();

    int lines = 0;
    for (char c : content)
    {
        if (c == '\n')
            ++lines;
    }

    if (!content.empty() && content.back() != '\n')
        ++lines;

    context->currentPath = path;
    updateStatusFilename(context);
    context->hasDocument = true;
    updateChannelMenuAvailability(context, content);
    updateDocumentMenuState(context);

    // If the editor is already open, switch its buffer to the newly opened
    // file only after the unsaved-changes prompt has been handled.
    if (context->preview && context->preview->visible())
        context->preview->showFile(context->currentPath, content);

    // Loading an ASM file updates the piano roll; the text editor is opened
    // automatically only when it was already visible.
    std::size_t tiePitchMismatchGroupCount = 0;
    std::size_t tiePitchMismatchNoteCount = 0;

    if (context->roll)
    {
        const std::vector<PianoRollNote>& notes = parsedNotes;
        context->roll->setNotes(notes);

        // setNotes() 同步触发 rebuildPlaybackMetadata()，
        // 因此这里读取的是刚加载文档的统计结果。
        if (context->playback)
        {
            tiePitchMismatchGroupCount =
                context->playback->getTiePitchMismatchGroupCount();

            tiePitchMismatchNoteCount =
                context->playback->getTiePitchMismatchNoteCount();
        }

        if (context->statusBar)
        {
            context->statusBar->setTimestamp(0.0);
            context->statusBar->setDuration(
                calculateMediaDuration(notes));
        }

        // Match PlaybackController::tick(): find the first active
        // tempo marker at the beginning of the song.
        int activeTempo = 0;
        int latestTempoPosition = -1;

        for (const auto& note : notes)
        {
            if (!note.isTempoMarker ||
                note.tempoValue <= 0 ||
                note.startBeat > 0)
                continue;

            if (note.startBeat >= latestTempoPosition)
            {
                latestTempoPosition = note.startBeat;
                activeTempo = note.tempoValue;
            }
        }

        if (context->statusBar)
            context->statusBar->setTempo(activeTempo);

        // Recompute FLTK's internal scroll-child bounds after the roll width
        // changes.
        if (context->scroll)
        {
            context->scroll->init_sizes();
            context->scroll->redraw();
        }

        if (context->window)
        {
            int screenX = 0;
            int screenY = 0;
            int screenW = 0;
            int screenH = 0;

            Fl::screen_xywh(
                screenX,
                screenY,
                screenW,
                screenH,
                context->window->x(),
                context->window->y()
            );

            const bool maximizedLike =
                screenW > 0 &&
                screenH > 0 &&
                context->window->w() >= screenW - 10 &&
                context->window->h() >= screenH - 100;

            const int contentWindowWidth =
                PianoKeyboard::KEYBOARD_WIDTH + context->roll->w();

            if (!maximizedLike &&
                contentWindowWidth < context->window->w())
            {
                context->window->resize(
                    context->window->x(),
                    context->window->y(),
                    contentWindowWidth,
                    context->window->h()
                );

                if (context->scroll)
                    context->scroll->init_sizes();
            }
        }

        if (context->ruler)
            context->ruler->setContentWidth(context->roll->w());

        if (context->horizontalBar &&
            context->window &&
            context->scroll)
        {
            const int contentWidth =
                (std::max)(1, context->roll->w());

            const int viewportWidth =
                (std::max)(1, context->scroll->w());

            const int maxScroll =
                (std::max)(0, contentWidth - viewportWidth);

            context->horizontalBar->bounds(0, maxScroll);

            context->horizontalBar->slider_size(
                (std::min)(
                    1.0,
                    static_cast<double>(viewportWidth) / contentWidth
                    )
            );

            // Always show the beginning of the newly loaded song.
            const int startX = 0;

            context->horizontalBar->value(startX);
            context->scroll->scroll_to(
                startX,
                context->scroll->yposition()
            );
            context->scroll->init_sizes();

            context->horizontalBar->redraw();
            context->scroll->redraw();

            if (context->ruler)
                context->ruler->redraw();
        }
    }

    fl_message(
        "File opened successfully!\n\n"
        "File: %s\n"
        "Size: %lu bytes\n"
        "Lines: %d",
        path.c_str(),
        static_cast<unsigned long>(content.size()),
        lines
    );
    const std::vector<std::string> missingDutyChannels =
        findMissingPulseDutyCycles(content);

    if (!missingDutyChannels.empty())
    {
        std::ostringstream warningMessage;

        warningMessage << "Warning\n\n";

        for (const std::string& channel : missingDutyChannels)
        {
            if (channel == "Noise")
            {
                warningMessage
                    << "Noise channel does not define noise_duty_cycle "
                    << "before its first noise_note.\n";
            }
            else
            {
                warningMessage
                    << channel
                    << " does not define duty_cycle "
                    << "before its first note.\n";
            }
        }

        warningMessage
            << "\nThe default duty cycle will be used during playback.";

        fl_alert("%s", warningMessage.str().c_str());
    }

    const std::vector<std::string> missingVolumeChannels =
        findMissingVolumeChannels(content);

    if (!missingVolumeChannels.empty())
    {
        std::ostringstream warningMessage;

        warningMessage << "Warning\n\n";

        for (const std::string& channel : missingVolumeChannels)
        {
            if (channel == "Noise")
            {
                warningMessage
                    << "Noise channel does not define volume "
                    << "before its first noise_note.\n";
            }
            else
            {
                warningMessage
                    << channel
                    << " does not define volume "
                    << "before its first note.\n";
            }
        }

        warningMessage
            << "\nThe channel will use Envelope mode during playback.";

        fl_alert("%s", warningMessage.str().c_str());
    }

    if (context->playback)
    {
        const auto& mismatchLines =
            context->playback->getTiePitchMismatchSourceLines();

        if (context->playback->hasTiePitchMismatch())
        {
            constexpr std::size_t kMaxDisplayedSourceLines = 30;

            std::ostringstream warningMessage;

            warningMessage
                << "Tie Group pitch mismatch detected.\n\n"
                << "Mismatching Tie Groups: "
                << tiePitchMismatchGroupCount
                << "\n"
                << "Mismatching Notes: "
                << tiePitchMismatchNoteCount
                << "\n\n";

            if (!mismatchLines.empty())
            {
                warningMessage
                    << "The following ASM source lines contain "
                    << "notes whose pitches differ from the first note "
                    << "in their Tie Group:\n\n";

                const std::size_t displayedLineCount =
                    std::min(
                        mismatchLines.size(),
                        kMaxDisplayedSourceLines
                    );

                for (std::size_t i = 0; i < displayedLineCount; ++i)
                {
                    warningMessage
                        << "Line "
                        << mismatchLines[i]
                        << '\n';
                }

                if (mismatchLines.size() > kMaxDisplayedSourceLines)
                {
                    warningMessage
                        << "\nAnd "
                        << (mismatchLines.size() - kMaxDisplayedSourceLines)
                        << " more source lines.";
                }
            }
            else
            {
                warningMessage
                    << "Original ASM source line information "
                    << "is unavailable.";
            }

            fl_alert("%s", warningMessage.str().c_str());
        }
    }
    return true;
}
void openAsmCallback(Fl_Widget*, void* data)
{
    AsmEditorContext* context =
        static_cast<AsmEditorContext*>(data);

    if (!context)
        return;

    // Preserve the existing behavior: resolve unsaved edits
    // before displaying the file chooser.
    if (!confirmOpenAsmReplacement(context))
        return;

    Fl_Native_File_Chooser chooser;
    chooser.title("Open ASM File");
    chooser.type(Fl_Native_File_Chooser::BROWSE_FILE);
    chooser.filter("ASM Files\t*.asm");

    if (chooser.show() != 0)
        return;

    const char* path = chooser.filename();

    if (!path)
        return;

    loadAsmFile(context, path);
}
void openAsmFileFromDrop(
    AsmEditorContext* context,
    const char* path)
{
    if (!context || !path || !*path)
        return;

    const std::string droppedPath(path);

    if (!isAsmFilePath(droppedPath))
    {
        fl_alert(
            "Unsupported file type.\n\n"
            "Please drop an ASM (.asm) file."
        );
        return;
    }

    // Use the same unsaved-changes protection as File > Open ASM.
    if (!confirmOpenAsmReplacement(context))
        return;

    loadAsmFile(context, droppedPath);
}
// Open the editable ASM text editor for the currently loaded file.
void openAsmTextEditorCallback(Fl_Widget*, void* data)
{
    AsmEditorContext* context = static_cast<AsmEditorContext*>(data);
    if (!context || !context->preview)
        return;
    if (context->currentPath.empty())
    {
        // A document created through Music Option is an untitled in-memory
        // document until the user saves it. Reopening the editor must reveal
        // its existing buffer instead of replacing that buffer with empty text.
        context->preview->show();
        context->preview->redraw();
        return;
    }
    // If the Text Editor window is already open, do not reload its buffer.
    // The user may have typed unsaved code, so repeating Edit > Open ASM Text
    // Editor must preserve the existing text and editor view unconditionally.
    if (context->preview->visible())
        return;

    std::string content, error;
    if (!readAsmFile(context->currentPath.c_str(), content, error))
    {
        fl_alert("Failed to read file:\n%s\n\nError: %s",
                 context->currentPath.c_str(), error.c_str());
        return;
    }
    // Validate ASM content when opening it in the Text Editor.
    std::string directiveError;
    if (!validateMusicDirectives(content, directiveError))
    {
        fl_alert("ASM validation failed:\n%s",
                 directiveError.c_str());
        return;
    }

    context->preview->showFile(context->currentPath, content);
}

// Save the current ASM file. If the text reader has the current file loaded,
// use its editable buffer; otherwise preserve the current file contents.
static bool getCurrentAsmContent(AsmEditorContext* context, std::string& content)
{
    if (!context)
        return false;

    // The editor may be hidden after being closed, but its buffer can still
    // contain the untitled document or unsaved edits. Prefer that buffer when
    // it represents the current document, regardless of window visibility.
    if (context->preview &&
        (context->currentPath.empty() ||
         context->preview->hasContentForPath(context->currentPath)))
    {
        char* text = context->preview->editorBufferText();
        content = text ? text : "";
        std::free(text);
        return true;
    }

    std::string error;
    if (!readAsmFile(context->currentPath.c_str(), content, error))
    {
        fl_alert("Failed to read file:\n%s\n\nError: %s",
                 context->currentPath.c_str(), error.c_str());
        return false;
    }
    return true;
}

static bool writeAsmFile(AsmEditorContext* context,
    const std::string& path,
    const std::string& content)
{
    // Complete ASM validation and parsing must succeed before
    // the destination file is opened or modified.
    std::vector<PianoRollNote> parsedNotes;
    std::string preparationError;
    std::vector<std::string> validationWarnings;

    if (!prepareAsmForPianoRoll(
            content,
            parsedNotes,
            preparationError,
            validationWarnings))
    {
        fl_alert("%s", preparationError.c_str());
        return false;
    }

    FILE* file = nullptr;
    const errno_t openResult = fopen_s(&file, path.c_str(), "wb");
    if (openResult != 0 || !file)
    {
        fl_alert("Failed to save ASM file:\n%s", path.c_str());
        return false;
    }
    const std::size_t written = std::fwrite(content.data(), 1, content.size(), file);
    const bool closeOk = std::fclose(file) == 0;
    if (written != content.size() || !closeOk)
    {
        fl_alert("An error occurred while saving:\n%s", path.c_str());
        return false;
    }

    const bool readerWasEditingThisFile =
        context->preview &&
        (context->currentPath.empty() ||
            context->preview->hasContentForPath(context->currentPath));
    context->currentPath = path;
    updateStatusFilename(context);
    if (readerWasEditingThisFile && context->preview)
        context->preview->setSavedPath(path);

    // Commit the already validated and parsed result.
    refreshPianoRollFromNotes(context, parsedNotes);

    fl_message("ASM file saved successfully:\n%s", path.c_str());
    return true;
}

void saveAsmCallback(Fl_Widget*, void* data)
{
    AsmEditorContext* context = static_cast<AsmEditorContext*>(data);
    std::string content;
    if (!getCurrentAsmContent(context, content))
        return;
    if (context->currentPath.empty())
    {
        saveAsmAsCallback(nullptr, data);
        return;
    }
    writeAsmFile(context, context->currentPath, content);
}

void saveAsmAsCallback(Fl_Widget*, void* data)
{
    AsmEditorContext* context = static_cast<AsmEditorContext*>(data);
    std::string content;
    if (!getCurrentAsmContent(context, content))
        return;

    Fl_Native_File_Chooser chooser;
    chooser.title("Save ASM File As");
    chooser.type(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
    chooser.filter("ASM Files\t*.asm");
    chooser.options(Fl_Native_File_Chooser::SAVEAS_CONFIRM);
    if (!context->currentPath.empty())
        chooser.preset_file(context->currentPath.c_str());

    if (chooser.show() != 0)
        return;
    const char* selectedPath = chooser.filename();
    if (!selectedPath || !*selectedPath)
        return;

    const std::string normalizedPath = ensureAsmExtension(selectedPath);
    writeAsmFile(context, normalizedPath, content);
}

// Create a new song by collecting its metadata first.
void newAsmCallback(Fl_Widget*, void* data)
{
    AsmEditorContext* context = static_cast<AsmEditorContext*>(data);
    if (!context || !context->preview)
        return;

    if (context->preview->hasUnsavedChanges())
    {
        const int choice = fl_choice(
            "The current ASM file has unsaved changes.\n\nSave changes before creating a new file?",
            "Cancel", "Save", "Don't Save");
        if (choice == 0)
            return;
        if (choice == 1)
        {
            std::string content;
            if (!getCurrentAsmContent(context, content))
                return;
            if (context->currentPath.empty())
            {
                saveAsmAsCallback(nullptr, data);
                // If Save As was cancelled or failed, do not discard the current document.
                if (context->currentPath.empty())
                    return;
            }
            else if (!writeAsmFile(context, context->currentPath, content))
                return;
        }
    }

    showMusicOptionDialog(context);
}

// Ask before leaving when the ASM text editor contains unsaved changes.
bool confirmExitIfUnsaved(AsmEditorContext* context)
{
    if (!context || !context->preview ||
        !context->preview->hasUnsavedChanges())
        return true;

    const int choice = fl_choice(
        "The current ASM file has unsaved changes.\n\nSave changes before exiting?",
        "Cancel", "Save", "Don't Save");
    if (choice == 0)
        return false;
    if (choice == 1)
    {
        std::string content;
        if (!getCurrentAsmContent(context, content))
            return false;
        if (context->currentPath.empty() ||
            !writeAsmFile(context, context->currentPath, content))
            return false;
    }
    return true; // Don't Save, or successfully saved.
}


// Close the current ASM document after resolving any unsaved edits.
void closeAsmCallback(Fl_Widget*, void* data)
{
    AsmEditorContext* context = static_cast<AsmEditorContext*>(data);
    if (!context || !context->preview)
        return;

    if (context->preview->hasUnsavedChanges())
    {
        const int choice = fl_choice(
            "The current ASM file has unsaved changes.\n\nSave changes before closing?",
            "Cancel", "Save", "Don't Save");
        if (choice == 0)
            return;
        if (choice == 1)
        {
            std::string content;
            if (!getCurrentAsmContent(context, content))
                return;
            if (context->currentPath.empty())
            {
                saveAsmAsCallback(nullptr, data);
                // Save As may have been cancelled or failed.
                if (context->currentPath.empty())
                    return;
            }
            else if (!writeAsmFile(context, context->currentPath, content))
                return;
        }
    }

    context->currentPath.clear();
    updateStatusFilename(context);

    if (context->statusBar)
    {
        context->statusBar->setTimestamp(0.0);
        context->statusBar->setDuration(0.0);
        context->statusBar->setTempo(0);
    }
    context->hasDocument = false;

    // Discard the closed document's text as well as its path/state. Otherwise
    // hasUnsavedChanges() compares the old buffer against its old baseline and
    // keeps prompting on subsequent New/Open/Exit commands.
    context->preview->hide();
    context->preview->setFileSilently("", "");
    context->preview->redraw();
    updateChannelMenuAvailability(context, std::string());
    updateDocumentMenuState(context);
    // Closing the document invalidates its ASM validation state.
    if (context->playback)
        context->playback->setAsmChannelEndMarkersValidated(false);

    if (context->roll)
        context->roll->setNotes(std::vector<PianoRollNote>());
    if (context->playback)
        context->playback->setDocumentLoaded(false);
    if (context->scroll)
    {
        context->scroll->init_sizes();
        context->scroll->scroll_to(0, 0);
        context->scroll->redraw();
    }
    if (context->ruler && context->roll)
        context->ruler->setContentWidth(context->roll->w());
    if (context->horizontalBar && context->roll && context->scroll)
    {
        const int contentWidth = (std::max)(1, context->roll->w());
        const int viewportWidth = (std::max)(1, context->scroll->w());
        const int maxScroll = (std::max)(0, contentWidth - viewportWidth);
        context->horizontalBar->bounds(0, maxScroll);
        // Reset the thumb size as well as its value. After closing a long song,
        // FLTK otherwise retains the old slider size, so the bar looks offset
        // even though the piano roll has returned to its one-measure width.
        context->horizontalBar->slider_size(
            (std::min)(1.0, static_cast<double>(viewportWidth) / contentWidth));
        context->horizontalBar->value(0);
        context->horizontalBar->redraw();
    }
}
