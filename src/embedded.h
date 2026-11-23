// Files compiled into the executable (shaders, fonts, icon): see cmake/embed.cmake and the
// EMBED_FILES list in CMakeLists.txt. Names are paths relative to the repo root.
#pragma once
#include <cstddef>

struct EmbeddedFile {
    const char* name;
    const unsigned char* data;  // followed by a 0 byte, so text files are valid C strings
    size_t size;                // without that 0 byte
};

// nullptr if `name` isn't embedded.
const EmbeddedFile* FindEmbedded(const char* name);

// Text file contents as a C string, or nullptr.
inline const char* EmbeddedText(const char* name) {
    const EmbeddedFile* f = FindEmbedded(name);
    return f ? reinterpret_cast<const char*>(f->data) : nullptr;
}
