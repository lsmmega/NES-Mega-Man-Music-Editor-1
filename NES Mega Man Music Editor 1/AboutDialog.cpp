#include "AboutDialog.h"
#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Help_View.H>
namespace {
constexpr const char* kAboutHtml = R"html(
<html><body>
<h2>NES Mega Man Music Editor 1</h2>
<p>Third-party software acknowledgements and license information.</p>
<h3>FLTK 1.4.5</h3>
<p>This application is based in part on the work of the <a href="https://www.fltk.org/">FLTK project</a>.</p>
<p>Copyright &copy; 1998-2026 by Bill Spitzak and others.</p>
<p>License: GNU Library General Public License (LGPL) with four additional exceptions, including permission for static linking subject to the FLTK license conditions.</p>
<p><a href="https://www.fltk.org/COPYING.php">FLTK license and exceptions</a></p>
<h3>NES_SND_EMU</h3>
<p>NES/Famicom sound library descended from blargg's Nes_Snd_Emu.</p>
<p>Copyright (C) 2003-2005 Shay Green.</p>
<p>License: GNU Lesser General Public License, version 2.1 (LGPL-2.1).</p>
<p>Full license text is included in the source at NES_SND_EMU/LICENSE.</p>
<p><a href="https://github.com/lsmmega/NES-Mega-Man-Music-Editor-1/blob/main/NES_SND_EMU/LICENSE">View LGPL-2.1 license</a></p>
<h3>SDL3 (Simple DirectMedia Layer)</h3>
<p>Copyright (C) 1997-2026 Sam Lantinga &lt;slouken@libsdl.org&gt;.</p>
<p>License: zlib License.</p>
<p>Permission is granted to use, modify, and redistribute this software, subject to these conditions:</p>
<ol><li>The origin must not be misrepresented; you must not claim that you wrote the original software.</li>
<li>Altered source versions must be plainly marked and not misrepresented as the original.</li>
<li>This notice may not be removed or altered from any source distribution.</li></ol>
<p><a href="https://github.com/libsdl-org/SDL/blob/main/LICENSE.txt">SDL3 license text</a></p>
<p>See THIRD_PARTY_NOTICES.md in the source repository for additional details.</p>
</body></html>)html";
}
AboutDialog::AboutDialog() : Fl_Double_Window(650, 520, "About NES Mega Man Music Editor 1")
{
    begin();
    auto* title = new Fl_Box(20, 12, 610, 32, "NES Mega Man Music Editor 1");
    title->labelfont(FL_BOLD); title->labelsize(20); title->align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
    auto* view = new Fl_Help_View(20, 55, 610, 395);
    view->value(kAboutHtml); view->textsize(13); view->textfont(FL_HELVETICA);
    auto* close = new Fl_Button(530, 465, 100, 32, "Close");
    close->callback(closeCallback, this);
    end(); resizable(view); set_non_modal(); callback(closeCallback, this);
}
void AboutDialog::closeCallback(Fl_Widget*, void* data)
{
    if (auto* dialog = static_cast<AboutDialog*>(data)) dialog->hide();
}
