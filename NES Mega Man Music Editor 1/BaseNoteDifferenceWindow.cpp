#include "SafeInteger.h"
#include "BaseNoteDifferenceWindow.h"

#include <FL/Fl.H>

#include <cctype>
#include <regex>
#include <string>
// Populate a note selection with the supported ASM note names.
static void populateNoteChoices(Fl_Choice& choice)
{
    static const char* notes[] = {
        "C", "Db", "D", "Eb", "E", "F",
        "Gb", "G", "Ab", "A", "Bb", "B"
    };

    for (int octave = 0; octave <= 7; ++octave)
    {
        for (const char* note : notes)
        {
            std::string name;

            if (note[1] == 'b')
            {
                name = std::string(note) +
                       std::to_string(octave);
            }
            else
            {
                name = std::string(note) + "_" +
                       std::to_string(octave);
            }

            choice.add(name.c_str());
        }
    }

    // Default selection: C_4.
    choice.value(48);
}

// Convert a supported ASM note name into its semitone key.
// C_0 = 0, C_1 = 12, ..., B_7 = 95.
static bool noteToKey(
    const std::string& noteName,
    int& key)
{
    static const std::regex pattern(
        R"(^(?:([A-G])_([0-7])|([DEGAB])b([0-7]))$)",
        std::regex_constants::icase
    );

    std::smatch match;

    if (!std::regex_match(noteName, match, pattern))
        return false;

    int pitch = 0;
    int octave = 0;

    const char letter = static_cast<char>(
        std::toupper(
            static_cast<unsigned char>(
                match[1].matched
                    ? match[1].str()[0]
                    : match[3].str()[0]
            )
        )
    );

    if (!parseSafeInteger(
            match[1].matched ? match[2].str() : match[4].str(),
            0, 7, octave))
        return false;

    switch (letter)
    {
    case 'C': pitch = 0; break;
    case 'D': pitch = 2; break;
    case 'E': pitch = 4; break;
    case 'F': pitch = 5; break;
    case 'G': pitch = 7; break;
    case 'A': pitch = 9; break;
    case 'B': pitch = 11; break;
    default:
        return false;
    }

    if (match[3].matched)
        --pitch;

    key = octave * 12 + pitch;
    return true;
}

BaseNoteDifferenceWindow::BaseNoteDifferenceWindow()
    : Fl_Double_Window(420, 230, "Base / Note Difference"),
      baseNoteChoice_(130, 25, 260, 30, "Base Note:"),
      noteChoice_(130, 70, 260, 30, "Note:"),
      differenceOutput_(130, 115, 260, 30, "Difference:"),
      statusOutput_(130, 155, 260, 30, "Result:"),
      calculateButton_(130, 195, 120, 30, "Calculate")
{
    begin();

    populateNoteChoices(baseNoteChoice_);
    populateNoteChoices(noteChoice_);

    differenceOutput_.value("");
    statusOutput_.value("Ready");

    calculateButton_.callback(
        calculateCallback,
        this
    );

    end();
}

void BaseNoteDifferenceWindow::calculateCallback(
    Fl_Widget*,
    void* data)
{
    auto* window =
        static_cast<BaseNoteDifferenceWindow*>(data);

    if (window)
        window->calculate();
}

void BaseNoteDifferenceWindow::calculate()
{
   const char* baseValue =
       baseNoteChoice_.text(baseNoteChoice_.value());

   const char* noteValue =
       noteChoice_.text(noteChoice_.value());

   if (!baseValue || !noteValue)
   {
       differenceOutput_.value("");
       statusOutput_.value("ERROR: Select both notes");
       return;
   }

   const std::string baseName = baseValue;
   const std::string noteName = noteValue;

    int baseKey = 0;
    int noteKey = 0;

    if (!noteToKey(baseName, baseKey))
    {
        differenceOutput_.value("");
        statusOutput_.value("ERROR: Invalid Base Note");
        return;
    }

    if (!noteToKey(noteName, noteKey))
    {
        differenceOutput_.value("");
        statusOutput_.value("ERROR: Invalid Note");
        return;
    }

    const int difference = noteKey - baseKey;

    const std::string differenceText =
        (difference > 0 ? "+" : "") +
        std::to_string(difference);

    differenceOutput_.value(differenceText.c_str());

    if (difference >= 1 && difference <= 31)
    {
        statusOutput_.value("PASS");
    }
    else
    {
        statusOutput_.value(
            "ERROR: Difference must be 1-31"
        );
    }

    redraw();
}