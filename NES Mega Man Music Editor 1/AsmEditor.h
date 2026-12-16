#pragma once

#include <FL/Fl.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Scrollbar.H>
#include <FL/Fl_Menu_Bar.H>
#include <FL/Fl_Text_Editor.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Text_Buffer.H>
#include <string>
#include <vector>
struct PianoRollNote;
class PianoRoll;
class MeasureRuler;
class StatusBar;
class BaseNoteDifferenceWindow;
class PianoKeyboard;
class RegisterWindow;
class AboutDialog;
struct AsmEditorContext;
void refreshAsmPreviewCallback(Fl_Widget*, void* data);

class AsmPreviewWindow : public Fl_Double_Window
{
public:
    AsmPreviewWindow()
        : Fl_Double_Window(800, 600, "Text Editor"),
        buffer_(),
        display_(10, 10, 780, 530),
        reloadButton_(10, 550, 100, 35, "Reload"),
        editorContext_(nullptr)
    {
        begin();

        display_.buffer(&buffer_);
        display_.textfont(FL_COURIER);
        display_.textsize(14);
        // Enable line numbers on the left side of the text editor.
        display_.linenumber_width(45);
        display_.linenumber_size(14);
        display_.linenumber_font(FL_COURIER);
        display_.linenumber_fgcolor(FL_DARK3);
        display_.linenumber_bgcolor(FL_BACKGROUND2_COLOR);
        display_.linenumber_format("%d");
        reloadButton_.callback(refreshAsmPreviewCallback, nullptr);
        resizable(display_);

        end();
    }

    void setEditorContext(AsmEditorContext* context)
    {
        editorContext_ = context;
        reloadButton_.callback(refreshAsmPreviewCallback, context);
    }

    void showFile(
        const std::string& path,
        const std::string& content)
    {
        buffer_.text(content.c_str());
        loadedPath_ = path;
        loadedContent_ = content;
        copy_label(path.c_str());
        show();
        redraw();
    }

    void setFileSilently(const std::string& path, const std::string& content)
    {
        buffer_.text(content.c_str());
        loadedPath_ = path;
        loadedContent_ = content;
        copy_label(path.empty() ? "Text Editor" : path.c_str());
    }

    // Use for newly generated in-memory documents: their current text exists,
    // but it has not been saved to disk yet and must trigger the unsaved prompt.
    void setFileAsUnsaved(const std::string& path, const std::string& content)
    {
        buffer_.text(content.c_str());
        loadedPath_ = path;
        loadedContent_.clear();
        copy_label(path.empty() ? "Text Editor" : path.c_str());
        redraw();
    }

    char* editorBufferText() const { return buffer_.text(); }
    bool hasContentForPath(const std::string& path) const
    {
        return !loadedPath_.empty() && loadedPath_ == path;
    }
    void setSavedPath(const std::string& path)
    {
        loadedPath_ = path;
        char* text = buffer_.text();
        loadedContent_ = text ? text : "";
        std::free(text);
        copy_label(path.c_str());
        redraw();
    }
    bool hasUnsavedChanges() const
    {
        char* text = buffer_.text();
        const std::string current = text ? text : "";
        std::free(text);
        return current != loadedContent_;
    }

private:
    Fl_Text_Buffer buffer_;
    std::string loadedPath_;
    std::string loadedContent_;
    Fl_Text_Editor display_;
    Fl_Button reloadButton_;
    AsmEditorContext* editorContext_;
};

// ==================== ==================== ====================
class PlaybackController;
struct AsmEditorContext
{
    BaseNoteDifferenceWindow* differenceWindow = nullptr;
    RegisterWindow* registerWindow = nullptr;
    AboutDialog* aboutDialog = nullptr;
    AsmPreviewWindow* preview = nullptr;
    PianoRoll* roll = nullptr;
    PlaybackController* playback = nullptr;
    PianoKeyboard* piano = nullptr;
    Fl_Scrollbar* horizontalBar = nullptr;
    Fl_Scroll* scroll = nullptr;
    Fl_Double_Window* window = nullptr;
    MeasureRuler* ruler = nullptr;
    Fl_Menu_Bar* menuBar = nullptr;
    std::string currentPath;
    bool hasDocument = false;
    StatusBar* statusBar = nullptr;
    bool channelAvailable[4] = { true, true, true, true };
    int selectedChannel = -1; // -1 means no channel is selected.
};



// File/document callbacks used by the main window's menus.
void openAsmCallback(Fl_Widget*, void* data);
void openAsmFileFromDrop(AsmEditorContext* context, const char* path);
void openAsmTextEditorCallback(Fl_Widget*, void* data);
void newAsmCallback(Fl_Widget*, void* data);
void closeAsmCallback(Fl_Widget*, void* data);
void saveAsmCallback(Fl_Widget*, void* data);
void saveAsmAsCallback(Fl_Widget*, void* data);
// Read an ASM source file into memory.
bool readAsmFile(
    const char* path,
    std::string& content,
    std::string& error);

bool confirmExitIfUnsaved(AsmEditorContext* context);
void updateDocumentMenuState(AsmEditorContext* context);
void updateChannelMenuAvailability(AsmEditorContext* context, const std::string& content);
bool refreshPianoRollFromAsm(
    AsmEditorContext* context,
    const std::string& content);

void refreshPianoRollFromNotes(
    AsmEditorContext* context,
    const std::vector<PianoRollNote>& notes);
