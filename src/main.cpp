#include "app/app.h"
#include "app/settings.h"

#include <QApplication>
#include <QCoreApplication>
#include <QFont>
#include <QLibraryInfo>
#include <QStyleFactory>
#include <QTranslator>

namespace {
// English is the source language. Korean is used when chosen in the settings
// window, or by default on a Korean Windows ("auto").
void installAppTranslator()
{
    if (!Settings::koreanUi()) return;
    auto *translator = new QTranslator(QCoreApplication::instance());
    if (translator->load(QStringLiteral("app_ko"), QCoreApplication::applicationDirPath()))
        QCoreApplication::installTranslator(translator);
    else
        delete translator;
    // Qt's own strings (standard dialog buttons): shipped next to the app by
    // the package script, or taken from the Qt installation during development.
    auto *qtTranslator = new QTranslator(QCoreApplication::instance());
    if (qtTranslator->load(QStringLiteral("qtbase_ko"), QCoreApplication::applicationDirPath() + QStringLiteral("/translations")) ||
        qtTranslator->load(QStringLiteral("qtbase_ko"), QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        QCoreApplication::installTranslator(qtTranslator);
    else
        delete qtTranslator;
}
}

int main(int argc, char *argv[])
{
    QApplication application(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("embistel"));
    QCoreApplication::setApplicationName(QStringLiteral("Vyra"));
    QCoreApplication::setApplicationVersion(QStringLiteral(VYRA_VERSION));
    installAppTranslator();
    application.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    application.setFont(QFont(QStringLiteral("Segoe UI"), 10));
    // Same visual language as LMDB Archiver: light surfaces, blue accents.
    application.setStyleSheet(QStringLiteral(
        "QDialog { background: #f6f7fb; }"
        "QGroupBox { background: #ffffff; border: 1px solid #d9dee8; border-radius: 9px; margin-top: 24px; padding: 10px 10px 8px 10px; }"
        "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 2px; top: 2px; padding: 0; color: #14213d; }"
        "QComboBox { background: #ffffff; border: 1px solid #ccd3df; border-radius: 7px; padding: 6px 10px; }"
        "QComboBox:focus { border: 2px solid #3478d4; padding: 5px 9px; }"
        "QLabel#DialogTitle { color: #14213d; font-size: 15px; font-weight: 700; }"
        "QLabel#DialogSubtitle { color: #667085; font-size: 9pt; }"
        "QProgressBar { background: #e9edf5; border: 0; border-radius: 6px; height: 14px; text-align: center; color: #14213d; }"
        "QProgressBar::chunk { border-radius: 6px; background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #3b82f6, stop:1 #6d28d9); }"
        "QPushButton { background: #ffffff; border: 1px solid #ccd3df; border-radius: 7px; padding: 6px 16px; }"
        "QPushButton:hover { background: #eaf2ff; border-color: #c7dafb; }"
        "QPushButton:default { background: #2563eb; color: #ffffff; border-color: #2563eb; }"));
    return App::run(application);
}
