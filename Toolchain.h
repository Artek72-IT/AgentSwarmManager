#pragma once
#include <QString>

// Where the agents' C++ tools are compiled from (ProjectPanel.cpp) and which folders their processes see on PATH
// (TaskTools.cpp). The release packages carry sdk/ (the QtCore headers and import library the tools link against) and,
// in the full package, mingw64/ (the MinGW 13.1 compiler); a developer build falls back to the compiler and Qt it was
// built with. ASM_MINGW_BIN and ASM_QT_SDK override both (tests/provider/ToolchainTest.cpp).
namespace Toolchain{

// The bin folder holding g++.exe, or empty when no compiler is available: C++ tools are then refused with
// unavailableMessage() and Python tools still work.
QString compilerBin(const QString &applicationDir);

// The Qt folder with include/QtCore and lib/libQt6Core.a, or empty.
QString qtSdk(const QString &applicationDir);

QString unavailableMessage();

}
