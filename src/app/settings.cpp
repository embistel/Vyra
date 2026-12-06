#include "app/settings.h"

#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QSettings>

namespace {
// Keys of this layout. The 0.2 options dialog stored LZ4 as the 7z method
// whenever it was accepted, so the one-click defaults use their own keys.
const QString kSevenZipMethod = QStringLiteral("quick/method7z");
const QString kEngine = QStringLiteral("quick/engine");
const QString kLanguage = QStringLiteral("ui/language");
}

vyra::CompressOptions Settings::compressOptions(vyra::Format format)
{
    vyra::CompressOptions o;
    o.format = format;
    switch (format) {
    case vyra::Format::SevenZip: o.method = sevenZipMethod(); break;
    case vyra::Format::Zip:
    case vyra::Format::Gzip: o.method = vyra::Method::Deflate; break;
    case vyra::Format::Lz4: o.method = vyra::Method::LZ4; break;
    }
    o.level = 1; // fastest: zlib-ng 1, zstd 1, LZ4 default
    o.backend = engine();
    return o;
}

vyra::Method Settings::sevenZipMethod()
{
    // Zstd: as fast as LZ4 on a many-core CPU and about a third smaller.
    const auto method = vyra::Method(QSettings().value(kSevenZipMethod, int(vyra::Method::Zstd)).toInt());
    return method == vyra::Method::LZ4 ? vyra::Method::LZ4 : vyra::Method::Zstd;
}

void Settings::setSevenZipMethod(vyra::Method method) { QSettings().setValue(kSevenZipMethod, int(method)); }

vyra::BackendKind Settings::engine()
{
    const auto kind = vyra::BackendKind(QSettings().value(kEngine, int(vyra::BackendKind::Auto)).toInt());
    return kind == vyra::BackendKind::Gpu || kind == vyra::BackendKind::Cpu ? kind : vyra::BackendKind::Auto;
}

void Settings::setEngine(vyra::BackendKind kind) { QSettings().setValue(kEngine, int(kind)); }

QString Settings::language()
{
    const QString code = QSettings().value(kLanguage, QStringLiteral("auto")).toString();
    return code == QStringLiteral("en") || code == QStringLiteral("ko") ? code : QStringLiteral("auto");
}

void Settings::setLanguage(const QString &code) { QSettings().setValue(kLanguage, code); }

bool Settings::koreanUi()
{
    const QString code = language();
    return code == QStringLiteral("ko") || (code == QStringLiteral("auto") && QLocale().language() == QLocale::Korean);
}

QString Settings::archivePathFor(const QStringList &inputs, const QString &extension)
{
    if (inputs.isEmpty()) return QDir::home().filePath(QStringLiteral("Archive.") + extension);
    const QFileInfo first(inputs.first());
    const QDir dir = first.absoluteDir();
    QString base = inputs.size() == 1 ? (first.isDir() ? first.fileName() : first.completeBaseName()) : dir.dirName();
    if (base.isEmpty()) base = QStringLiteral("Archive"); // a drive root
    QString candidate = dir.filePath(base + u'.' + extension);
    for (int i = 2; QFileInfo::exists(candidate); ++i)
        candidate = dir.filePath(QStringLiteral("%1 (%2).%3").arg(base).arg(i).arg(extension));
    return candidate;
}
