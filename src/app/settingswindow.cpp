#include "app/settingswindow.h"

#include "app/qtbridge.h"
#include "app/settings.h"
#include "core/backend.h"
#include "platform/shellintegration.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace {
void selectData(QComboBox *box, const QVariant &value)
{
    const int i = box->findData(value);
    if (i >= 0) box->setCurrentIndex(i);
}

QLabel *noteLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("DialogSubtitle"));
    label->setWordWrap(true);
    return label;
}
}

SettingsWindow::SettingsWindow(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Vyra"));
    setWindowIcon(QIcon(QStringLiteral(":/icons/app.svg")));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 16, 18, 14);
    layout->setSpacing(12);

    auto *title = new QLabel(QStringLiteral("Vyra %1").arg(QStringLiteral(VYRA_VERSION)), this);
    title->setObjectName(QStringLiteral("DialogTitle"));
    layout->addWidget(title);
    layout->addWidget(noteLabel(tr("Right-click files or folders in Explorer to compress them, and archives to extract them. "
                                   "Vyra has no window of its own: a progress window appears while it works."),
                                this));

    // Explorer menu
    auto *shellBox = new QGroupBox(tr("Explorer menu"), this);
    auto *shellLayout = new QVBoxLayout(shellBox);
    m_shellState = noteLabel(QString(), shellBox);
    m_shellState->setObjectName(QString());
    shellLayout->addWidget(m_shellState);
    auto *shellButtons = new QHBoxLayout;
    m_shellInstall = new QPushButton(shellBox);
    m_shellRemove = new QPushButton(tr("Remove"), shellBox);
    shellButtons->addWidget(m_shellInstall);
    shellButtons->addWidget(m_shellRemove);
    shellButtons->addStretch(1);
    shellLayout->addLayout(shellButtons);
    shellLayout->addWidget(noteLabel(tr("No administrator rights are needed. On Windows 11 the entries are under \"Show more options\"."), shellBox));
    layout->addWidget(shellBox);
    connect(m_shellInstall, &QPushButton::clicked, this, &SettingsWindow::installShell);
    connect(m_shellRemove, &QPushButton::clicked, this, &SettingsWindow::removeShell);

    // Compression
    auto *compressBox = new QGroupBox(tr("Compression"), this);
    auto *compressLayout = new QVBoxLayout(compressBox);
    auto *form = new QFormLayout;
    form->setHorizontalSpacing(14);
    compressLayout->addLayout(form);
    m_method = new QComboBox(compressBox);
    m_method->addItem(tr("Zstd: small and fast (recommended)"), int(vyra::Method::Zstd));
    m_method->addItem(tr("LZ4: fastest, larger archives"), int(vyra::Method::LZ4));
    selectData(m_method, int(Settings::sevenZipMethod()));
    form->addRow(tr(".7z method:"), m_method);
    m_engine = new QComboBox(compressBox);
    m_engine->addItem(tr("Automatic"), int(vyra::BackendKind::Auto));
    m_engine->addItem(tr("GPU (NVIDIA nvCOMP)"), int(vyra::BackendKind::Gpu));
    m_engine->addItem(tr("CPU (all cores)"), int(vyra::BackendKind::Cpu));
    selectData(m_engine, int(Settings::engine()));
    form->addRow(tr("Engine:"), m_engine);
    // Wrapped notes below the form: a QFormLayout row underestimates their height.
    const vyra::GpuStatus gpu = vyra::queryGpu();
    compressLayout->addWidget(noteLabel(gpu.available ? tr("GPU: %1").arg(fromUtf8(gpu.description))
                                                      : tr("GPU unavailable (%1): the CPU is used.").arg(fromUtf8(gpu.description)),
                                        compressBox));
    compressLayout->addWidget(noteLabel(tr(".zip uses Deflate and opens anywhere. .7z with Zstd or LZ4 opens in NanaZip, 7-Zip-zstd, "
                                           "or the official 7-Zip with the lz4/zstd codec plugin."),
                                        compressBox));
    layout->addWidget(compressBox);
    connect(m_method, &QComboBox::currentIndexChanged, this,
            [this] { Settings::setSevenZipMethod(vyra::Method(m_method->currentData().toInt())); });
    connect(m_engine, &QComboBox::currentIndexChanged, this,
            [this] { Settings::setEngine(vyra::BackendKind(m_engine->currentData().toInt())); });

    // Language
    auto *languageRow = new QHBoxLayout;
    languageRow->addWidget(new QLabel(tr("Language:"), this));
    m_language = new QComboBox(this);
    m_language->addItem(tr("Automatic (Windows)"), QStringLiteral("auto"));
    m_language->addItem(QStringLiteral("English"), QStringLiteral("en"));
    m_language->addItem(QStringLiteral("한국어"), QStringLiteral("ko"));
    selectData(m_language, Settings::language());
    languageRow->addWidget(m_language);
    m_languageNote = noteLabel(QString(), this);
    languageRow->addWidget(m_languageNote, 1);
    layout->addLayout(languageRow);
    connect(m_language, &QComboBox::currentIndexChanged, this, &SettingsWindow::languageChanged);

    auto *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto *close = new QPushButton(tr("Close"), this);
    close->setDefault(true);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);

    refreshShellState();
}

void SettingsWindow::refreshShellState()
{
    if (ShellIntegration::isInstallerManaged()) {
        if (ShellIntegration::hasPortableMenu()) {
            // HKCU wins over HKLM: a portable copy's menu hides the installer's.
            m_shellState->setText(tr("Installed by the Vyra installer, but a per-user menu from a portable copy hides it."));
            m_shellRemove->setText(tr("Remove the per-user menu"));
            m_shellRemove->setVisible(true);
        } else {
            m_shellState->setText(tr("Installed by the Vyra installer. Change or remove it in Windows Installed apps."));
            m_shellRemove->setVisible(false);
        }
        m_shellInstall->setVisible(false);
        fitToContents();
        return;
    }
    const bool installed = ShellIntegration::isInstalled();
    const QString registered = ShellIntegration::registeredExecutable();
    const bool ours = registered.compare(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()), Qt::CaseInsensitive) == 0;
    if (!installed)
        m_shellState->setText(tr("Not installed."));
    else if (ours || registered.isEmpty())
        m_shellState->setText(tr("Installed for the current user."));
    else
        m_shellState->setText(tr("Installed for another copy of Vyra:\n%1").arg(registered));
    m_shellInstall->setText(!installed ? tr("Add to the Explorer menu") : ours ? tr("Refresh") : tr("Use this copy"));
    m_shellInstall->setVisible(true);
    m_shellRemove->setText(tr("Remove"));
    m_shellRemove->setVisible(installed);
    fitToContents();
}

// Fixed width; the height follows the wrapped text (a dialog's size hint
// ignores height-for-width, which squeezed the rows).
void SettingsWindow::fitToContents()
{
    constexpr int kWidth = 580;
    const int height = heightForWidth(kWidth);
    setFixedSize(kWidth, height > 0 ? height : sizeHint().height());
}

void SettingsWindow::installShell()
{
    QString error;
    if (!ShellIntegration::install(QCoreApplication::applicationFilePath(), Settings::koreanUi(), &error)) showError(error);
    refreshShellState();
}

void SettingsWindow::removeShell()
{
    QString error;
    if (!ShellIntegration::uninstall(&error)) showError(error);
    refreshShellState();
}

void SettingsWindow::languageChanged()
{
    const QString code = m_language->currentData().toString();
    Settings::setLanguage(code);
    // This copy's menu follows the app language; an MSI menu follows Windows'.
    const QString exe = QCoreApplication::applicationFilePath();
    if (ShellIntegration::hasPortableMenu() &&
        ShellIntegration::registeredExecutable().compare(QDir::toNativeSeparators(exe), Qt::CaseInsensitive) == 0)
        ShellIntegration::install(exe, Settings::koreanUi());
    m_languageNote->setText(tr("Applies the next time Vyra starts."));
    fitToContents();
}

void SettingsWindow::showError(const QString &message) { QMessageBox::critical(this, QStringLiteral("Vyra"), message); }
