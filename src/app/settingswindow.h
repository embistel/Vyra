#pragma once

#include <QDialog>

class QComboBox;
class QLabel;
class QPushButton;

// What `Vyra.exe` shows when started without paths: the Explorer menu state
// (add / refresh / remove for a portable copy), the 7z method, the
// compression engine and the language. Changes apply at once.
class SettingsWindow final : public QDialog {
    Q_OBJECT
public:
    explicit SettingsWindow(QWidget *parent = nullptr);

private:
    void refreshShellState();
    void installShell();
    void removeShell();
    void languageChanged();
    void fitToContents();
    void showError(const QString &message);

    QLabel *m_shellState = nullptr;
    QPushButton *m_shellInstall = nullptr;
    QPushButton *m_shellRemove = nullptr;
    QComboBox *m_method = nullptr;
    QComboBox *m_engine = nullptr;
    QComboBox *m_language = nullptr;
    QLabel *m_languageNote = nullptr;
};
