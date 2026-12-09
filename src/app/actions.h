#pragma once

#include "core/archive.h"

#include <vector>

// The Explorer verbs. Each runs the core job behind a progress window and
// reports problems itself.
namespace Actions {
// <name>.7z / <name>.zip next to the inputs with the default settings
// (Settings::compressOptions). Returns the created archive or "".
vyra::fs::path compressQuick(const std::vector<vyra::fs::path> &inputs, vyra::Format format);
// gz / lz4: every file of the inputs (folders: every file inside) becomes
// <file>.gz / <file>.lz4 next to it. Returns false on failure or cancel.
bool compressEach(const std::vector<vyra::fs::path> &inputs, const vyra::CompressOptions &options);
// Extracts everything; asks once when files would be replaced.
bool extract(const vyra::fs::path &archive, const vyra::fs::path &destination);
bool test(const vyra::fs::path &archive);
// "Extract Here": straight into the archive's folder when it has a single
// top-level item, otherwise into a new folder named after the archive.
vyra::fs::path smartDestination(const vyra::fs::path &archive);
vyra::fs::path folderDestination(const vyra::fs::path &archive);
bool isArchivePath(const vyra::fs::path &path);
}
