#pragma once

// Windows file dialogs.

#include <windows.h>

#include <string>

namespace bh::viewer {

// Open reads .bh and imports Sculptris .sc1; Save writes .bh only.
constexpr const char* kOpenFilter =
    "Models (*.bh, *.sc1)\0*.bh;*.sc1\0bildhauer models (*.bh)\0*.bh\0Sculptris models (*.sc1)\0*.sc1\0All files\0*.*\0";
constexpr const char* kBhFilter = "bildhauer models (*.bh)\0*.bh\0All files\0*.*\0";
constexpr const char* kObjFilter = "Wavefront OBJ (*.obj)\0*.obj\0All files\0*.*\0";
constexpr const char* kImageFilter = "Images\0*.png;*.jpg;*.jpeg;*.bmp;*.tif\0All files\0*.*\0";

// The chosen file, or an empty string if the dialog was cancelled.
std::string openFileDialog(HWND owner, const char* filter);
std::string saveFileDialog(HWND owner, const char* filter, const std::string& suggested, const char* extension);

}  // namespace bh::viewer
