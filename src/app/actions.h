#pragma once

#include "core/archive.h"

#include <QString>
#include <QStringList>

class QWidget;

// The Explorer verbs. Each runs the core job behind a progress window and
// reports problems itself.
namespace Actions {
// <name>.7z / <name>.zip next to the inputs with the fastest settings
// (Settings::compressOptions). Returns the created archive or "".
QString compressQuick(QWidget *parent, const QStringList &inputs, vyra::Format format);
// gz / lz4: every file of the inputs (folders: every file inside) becomes
// <file>.gz / <file>.lz4 next to it. Returns false on failure or cancel.
bool compressEach(QWidget *parent, const QStringList &inputs, const vyra::CompressOptions &options);
// Extracts everything; asks once when files would be replaced.
bool extract(QWidget *parent, const QString &archive, const QString &destination);
bool test(QWidget *parent, const QString &archive);
// "Extract Here": straight into the archive's folder when it has a single
// top-level item, otherwise into a new folder named after the archive.
QString smartDestination(const QString &archive);
QString folderDestination(const QString &archive);
bool isArchivePath(const QString &path);
}
