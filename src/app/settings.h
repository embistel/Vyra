#pragma once

#include "core/archive.h"

#include <QString>
#include <QStringList>

// User preferences (QSettings) behind the one-click Explorer verbs. There is
// no options dialog: every verb compresses with the fastest settings, and the
// settings window only picks the 7z method, the engine and the language.
namespace Settings {
// Options for a one-click verb: 7z with the chosen method (Zstd by default),
// zip with Deflate, gz / lz4 with their only method; the default level 1
// (fastest for Zstd and LZ4, zlib-ng 2 for Deflate), 64 KiB chunks, the
// chosen engine.
vyra::CompressOptions compressOptions(vyra::Format format);

vyra::Method sevenZipMethod();   // Zstd or LZ4
void setSevenZipMethod(vyra::Method method);
vyra::BackendKind engine();      // compression engine: Auto, GPU or CPU
void setEngine(vyra::BackendKind kind);

QString language();              // "en" (the default) or "ko"
void setLanguage(const QString &code);
bool koreanUi();

// "<name>.<ext>" next to the inputs ("<name> (2).<ext>", ... when taken):
// one input gives its own name, several give their folder's name.
QString archivePathFor(const QStringList &inputs, const QString &extension);
}
