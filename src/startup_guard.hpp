// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// What the game says when it cannot start, or stops when it should not
// (issue #213: where the graphics driver gave no OpenGL, the game closed
// with nothing on the screen and nothing said).
#pragma once

#include <string>

namespace gh::startup {

// A stop the game did not expect - a crash (Windows: the exception, its code
// and where it happened, as <module>+<offset>) or an error nothing caught -
// writes <dir>crash.txt with the version and the computer, and says so in a
// window of the system's (Windows; Linux: zenity's or kdialog's).
void installCrashReport(const std::string& dir, const std::string& version);
// The computer, once the window is open (the system, the processor, the
// graphics card, OpenGL's version), for the report.
void setDetails(const std::string& details);
// A message in a window of the system's (Windows; Linux: zenity's or
// kdialog's when there), and on the standard error.
void fatalMessage(const std::string& title, const std::string& text);

}  // namespace gh::startup
