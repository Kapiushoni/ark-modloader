// PNG files -> UTexture2D at run time (mod icons, the panel's own icons). Game thread.
#pragma once
#include <string>

#include "ue4.h"

namespace texture {

// Loads `path` (PNG / JPG / TGA / BMP) into a transient texture kept alive for the rest of the
// game; cached by path and file time. nullptr if the file is missing or cannot be decoded.
ue4::UObject* Load(const std::string& path);

}  // namespace texture
